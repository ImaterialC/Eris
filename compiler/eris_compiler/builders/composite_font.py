"""Deterministic composite TrueType font builder for Eris Android (Unity 6000 target 13)."""
from __future__ import annotations

import copy
import hashlib
import io
import json
import struct
import urllib.request
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable, Iterable, Optional

from eris_compiler.builders.nunito import NUNITO, _validate

DONORS_CATALOG_PATH = Path(__file__).resolve().parent.parent.parent / "data" / "font_donors.json"

# Deterministic fixed Mac epoch timestamp (2026-01-01 00:00:00 UTC in seconds since 1904-01-01).
_FIXED_SFNT_TIMESTAMP = 3850070400

# Always sourced from Noto Sans Symbols 2 and optically calibrated to Nunito cap-height.
CALIBRATED_ARROW_CP = 0x25BA  # ►

REQUIRED_CODEPOINTS: tuple[int, ...] = tuple(
    ord(c)
    for c in (
        "A►▸▶♡♥★☆♪♫◆◇■□※✿・…─―～①「」『』【】\u3000あア漢"
    )
)

# Compact ExtraBold baseline ranges: CJK punct, kana, fullwidth forms, and common UI symbols.
_COMPACT_STATIC_RANGES: tuple[tuple[int, int], ...] = (
    (0x2010, 0x203E),
    (0x2190, 0x21FF),
    (0x2460, 0x2473),
    (0x2500, 0x25FF),
    (0x2600, 0x26FF),
    (0x2700, 0x27BF),
    (0x3000, 0x30FF),
    (0xFF00, 0xFFEF),
)


@dataclass(frozen=True)
class ResolvedDonor:
    donor_id: str
    path: Path
    sha256: str
    license: str
    # Resolve an optional peer using the same catalog, cache and download policy.
    resolve_peer: Optional[Callable[[str], Optional[ResolvedDonor]]] = field(
        default=None, repr=False, compare=False
    )


@dataclass(frozen=True)
class CompositeFontArtifact:
    filename: str
    bundle_bytes: bytes
    bundle_sha256: str
    ttf_sha256: str
    glyph_count: int
    donors: tuple[str, ...]
    license: str
    ranges: list[list[int]]


def load_donor_catalog(path: Path = DONORS_CATALOG_PATH) -> dict[str, dict[str, str]]:
    data = json.loads(path.read_text(encoding="utf-8"))
    donors = data.get("donors")
    if not isinstance(donors, dict):
        raise ValueError(f"Invalid font donor catalog: {path}")
    return donors


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fp:
        for chunk in iter(lambda: fp.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def resolve_ofl_donors(
    *,
    donor_fonts_dir: Optional[Path] = None,
    cache_dir: Optional[Path] = None,
    fetch_donors: bool = False,
    required_ids: Iterable[str] = (
        "mplus_rounded_1c_bold",
        "mplus_rounded_1c_extrabold",
        "noto_sans_symbols2_regular",
    ),
    catalog_path: Path = DONORS_CATALOG_PATH,
) -> Optional[dict[str, ResolvedDonor]]:
    """Resolve pinned OFL donor TTFs with strict SHA-256 verification.

    Returns None when donors are unavailable offline (fetch_donors=False).
    Raises ValueError on SHA-256 mismatch or download failure when fetch_donors=True.
    """
    catalog = load_donor_catalog(catalog_path)
    cache_root = (cache_dir / "font_donors") if cache_dir else None

    def resolve_one(donor_id: str) -> Optional[ResolvedDonor]:
        entry = catalog.get(donor_id)
        if not entry:
            raise ValueError(f"Unknown donor id '{donor_id}' in {catalog_path}")
        expected_sha = str(entry["sha256"]).lower()
        filename = str(entry["file"])
        url = str(entry["url"])
        lic = str(entry.get("license", "OFL-1.1"))

        found: Optional[Path] = None
        if donor_fonts_dir:
            cand = donor_fonts_dir / filename
            if cand.is_file():
                found = cand
        if found is None and cache_root:
            for cand in (cache_root / expected_sha / filename, cache_root / expected_sha, cache_root / filename):
                if cand.is_file():
                    found = cand
                    break

        if found is None:
            if not fetch_donors:
                return None
            if cache_root is None:
                raise ValueError("--fetch-font-donors requires a cache directory")
            dest = cache_root / expected_sha / filename
            dest.parent.mkdir(parents=True, exist_ok=True)
            req = urllib.request.Request(url, headers={"User-Agent": "ProjectEris-Compiler/1"})
            with urllib.request.urlopen(req, timeout=60) as resp:
                raw = resp.read()
            actual = hashlib.sha256(raw).hexdigest()
            if actual != expected_sha:
                raise ValueError(
                    f"Downloaded donor '{donor_id}' SHA-256 mismatch: expected {expected_sha}, got {actual}"
                )
            tmp = dest.with_suffix(".tmp")
            tmp.write_bytes(raw)
            tmp.replace(dest)
            found = dest
        else:
            actual = _sha256_file(found)
            if actual != expected_sha:
                raise ValueError(
                    f"Local donor '{found}' SHA-256 mismatch for '{donor_id}': "
                    f"expected {expected_sha}, got {actual}"
                )

        return ResolvedDonor(
            donor_id=donor_id,
            path=found,
            sha256=expected_sha,
            license=lic,
            resolve_peer=resolve_one,
        )

    resolved: dict[str, ResolvedDonor] = {}
    for donor_id in required_ids:
        donor = resolve_one(donor_id)
        if donor is None:
            return None
        resolved[donor_id] = donor
    return resolved


def extract_bmp_cmap_ranges(ttf_bytes: bytes) -> list[list[int]]:
    """Pure-struct SFNT BMP cmap range extractor (zero fontTools dependency for validation)."""
    if len(ttf_bytes) < 12:
        raise ValueError("Truncated SFNT header")
    _, num_tables = struct.unpack(">4sH", ttf_bytes[:6])
    tables: dict[str, tuple[int, int]] = {}
    for i in range(num_tables):
        off = 12 + i * 16
        if off + 16 > len(ttf_bytes):
            break
        tag, _, tbl_off, tbl_len = struct.unpack(">4sIII", ttf_bytes[off : off + 16])
        tables[tag.decode("latin1")] = (tbl_off, tbl_len)
    if "cmap" not in tables:
        raise ValueError("SFNT missing cmap table")

    cmap_off, _ = tables["cmap"]
    num_sub = struct.unpack(">H", ttf_bytes[cmap_off + 2 : cmap_off + 4])[0]
    cps: set[int] = set()
    for i in range(num_sub):
        pid, eid, sub_off = struct.unpack(">HHI", ttf_bytes[cmap_off + 4 + i * 8 : cmap_off + 12 + i * 8])
        sub = cmap_off + sub_off
        fmt = struct.unpack(">H", ttf_bytes[sub : sub + 2])[0]
        if fmt == 4 and (pid == 0 or (pid == 3 and eid in (1, 10))):
            seg2 = struct.unpack(">H", ttf_bytes[sub + 6 : sub + 8])[0]
            seg = seg2 // 2
            ends = struct.unpack(f">{seg}H", ttf_bytes[sub + 14 : sub + 14 + seg2])
            starts = struct.unpack(f">{seg}H", ttf_bytes[sub + 16 + seg2 : sub + 16 + 2 * seg2])
            deltas = struct.unpack(f">{seg}h", ttf_bytes[sub + 16 + 2 * seg2 : sub + 16 + 3 * seg2])
            ranges = struct.unpack(f">{seg}H", ttf_bytes[sub + 16 + 3 * seg2 : sub + 16 + 4 * seg2])
            for idx, (s, e, d, r) in enumerate(zip(starts, ends, deltas, ranges)):
                if s == 0xFFFF and e == 0xFFFF:
                    continue
                for cp in range(s, e + 1):
                    if cp < 0x20 or 0xD800 <= cp <= 0xDFFF or cp == 0xFFFD:
                        continue
                    if r == 0:
                        gid = (cp + d) & 0xFFFF
                    else:
                        ro = sub + 16 + 3 * seg2 + idx * 2 + r + (cp - s) * 2
                        gid = struct.unpack(">H", ttf_bytes[ro : ro + 2])[0]
                        if gid:
                            gid = (gid + d) & 0xFFFF
                    if gid:
                        cps.add(cp)
        elif fmt == 12 and (pid == 0 or (pid == 3 and eid == 10)):
            ng = struct.unpack(">I", ttf_bytes[sub + 12 : sub + 16])[0]
            for j in range(ng):
                sc, ec, sg = struct.unpack(">III", ttf_bytes[sub + 16 + j * 12 : sub + 28 + j * 12])
                if sc > 0xFFFF:
                    break
                ec_bmp = min(ec, 0xFFFF)
                for cp in range(max(sc, 0x20), ec_bmp + 1):
                    if 0xD800 <= cp <= 0xDFFF or cp == 0xFFFD:
                        continue
                    if sg + (cp - sc) > 0:
                        cps.add(cp)
    return _compress_ranges(cps)


def _compress_ranges(codepoints: Iterable[int]) -> list[list[int]]:
    ordered = sorted(c for c in codepoints if 0x20 <= c <= 0xFFFF and not (0xD800 <= c <= 0xDFFF) and c != 0xFFFD)
    if not ordered:
        return []
    out: list[list[int]] = []
    lo = hi = ordered[0]
    for cp in ordered[1:]:
        if cp == hi + 1:
            hi = cp
        else:
            out.append([lo, hi])
            lo = hi = cp
    out.append([lo, hi])
    return out


def build_compact_extrabold_charset(extra_kanji: Iterable[int] = ()) -> set[int]:
    allowed: set[int] = set(REQUIRED_CODEPOINTS)
    for lo, hi in _COMPACT_STATIC_RANGES:
        allowed.update(range(lo, hi + 1))
    for cp in extra_kanji:
        if 0x20 <= cp <= 0xFFFF and not (0xD800 <= cp <= 0xDFFF) and cp != 0xFFFD:
            allowed.add(cp)
    return allowed


def _convert_cff_donor(source):
    """Draw the default CFF/CFF2 outlines into a static TrueType donor."""
    from fontTools.fontBuilder import FontBuilder
    from fontTools.pens.cu2quPen import Cu2QuPen
    from fontTools.pens.ttGlyphPen import TTGlyphPen

    order = source.getGlyphOrder()
    glyph_set = source.getGlyphSet()
    glyphs = {}
    for name in order:
        pen = TTGlyphPen(glyph_set)
        glyph_set[name].draw(Cu2QuPen(pen, max_err=1.0, reverse_direction=True))
        glyphs[name] = pen.glyph()

    builder = FontBuilder(source["head"].unitsPerEm, isTTF=True)
    builder.setupGlyphOrder(order)
    builder.setupGlyf(glyphs)
    # Quadratic control points can change xMin. Keep the original advances.
    metrics = source["hmtx"].metrics
    builder.setupHorizontalMetrics({
        name: (metrics[name][0], glyph.xMin if glyph.numberOfContours else metrics[name][1])
        for name, glyph in glyphs.items()
    })
    builder.setupPost()
    font = builder.font
    font["maxp"].numGlyphs = len(order)
    font["head"].created = font["head"].modified = _FIXED_SFNT_TIMESTAMP
    for tag in ("cmap", "hhea", "name", "OS/2"):
        if tag in source:
            font[tag] = source[tag]
    return font


def _prepare_donor_ttf(donor_bytes: bytes, target_upem: int):
    from fontTools.ttLib import TTFont
    from fontTools.ttLib.scaleUpem import scale_upem

    font = TTFont(io.BytesIO(donor_bytes), recalcTimestamp=False)
    if "glyf" not in font:
        if "CFF " not in font and "CFF2" not in font:
            raise ValueError("Donor font has no glyf, CFF or CFF2 outlines")
        font = _convert_cff_donor(font)
    for tag in ("vhea", "vmtx", "VORG", "DSIG"):
        if tag in font:
            del font[tag]
    if font["head"].unitsPerEm != target_upem:
        scale_upem(font, target_upem)
    return font


def _decompose_to_simple_glyph(font, glyph_name: str):
    from fontTools.pens.ttGlyphPen import TTGlyphPen

    glyph_set = font.getGlyphSet()
    pen = TTGlyphPen(None)
    glyph_set[glyph_name].draw(pen)
    return pen.glyph()


def _calibrate_arrow_glyph(donor_font, donor_gname: str, cap_height: int, space_advance: int, glyf_table):
    """Calibrate ► (U+25BA) to PC-matched compact proportion (0.68x cap-height, 0.95:1 w/h)."""
    from fontTools.ttLib.tables._g_l_y_f import GlyphCoordinates

    glyph = _decompose_to_simple_glyph(donor_font, donor_gname)
    glyph.recalcBounds(glyf_table)
    if glyph.numberOfContours <= 0:
        return glyph, (space_advance, 0)

    w = glyph.xMax - glyph.xMin
    h = glyph.yMax - glyph.yMin
    if w <= 0 or h <= 0:
        return glyph, (space_advance, 0)

    # Match Windows Arial (1.00:1) / MS Gothic (0.94:1) compact pointer proportion
    # rather than Noto Sans Symbols 2's elongated U+25BA (1.92:1).
    target_h = 0.68 * float(cap_height)
    target_w = 0.95 * target_h
    scale_x = target_w / float(w)
    scale_y = target_h / float(h)
    old_y_mid = (glyph.yMin + glyph.yMax) * 0.5
    target_y_mid = cap_height * 0.48
    lsb = max(50, int(round(space_advance * 0.30)))

    new_coords = []
    for x, y in glyph.coordinates:
        nx = int(round((x - glyph.xMin) * scale_x + lsb))
        ny = int(round((y - old_y_mid) * scale_y + target_y_mid))
        new_coords.append((nx, ny))
    glyph.coordinates = GlyphCoordinates(new_coords)
    glyph.recalcBounds(glyf_table)
    new_w = max(1, glyph.xMax - glyph.xMin)
    adv = int(round(new_w + 2 * lsb))
    return glyph, (adv, int(glyph.xMin))


def _copy_donor_glyph(
    src_font,
    src_name: str,
    prefix: str,
    dst_glyf,
    dst_hmtx: dict[str, tuple[int, int]],
    dst_order: list[str],
    copied: dict[str, str],
) -> str:
    if src_name in copied:
        return copied[src_name]

    dst_name = f"{prefix}{src_name}"
    if dst_name in dst_glyf.glyphs:
        suffix = 1
        while f"{dst_name}_{suffix}" in dst_glyf.glyphs:
            suffix += 1
        dst_name = f"{dst_name}_{suffix}"
    copied[src_name] = dst_name

    src_glyf = src_font["glyf"]
    glyph = copy.deepcopy(src_glyf[src_name])
    glyph.removeHinting()

    if glyph.isComposite():
        for comp in glyph.components:
            comp.glyphName = _copy_donor_glyph(
                src_font, comp.glyphName, prefix, dst_glyf, dst_hmtx, dst_order, copied
            )

    dst_glyf[dst_name] = glyph
    dst_hmtx[dst_name] = src_font["hmtx"].metrics.get(src_name, (1000, 0))
    dst_order.append(dst_name)
    return dst_name


def _rebuild_unicode_cmap(font, mapping: dict[int, str]) -> None:
    from fontTools.ttLib.tables._c_m_a_p import cmap_format_4, cmap_format_12, table__c_m_a_p

    bmp = {cp: gn for cp, gn in mapping.items() if 0 <= cp <= 0xFFFF}
    cmap = table__c_m_a_p()
    cmap.tableVersion = 0
    subtables = []
    for platform_id, plat_enc_id in ((0, 3), (3, 1)):
        st4 = cmap_format_4(4)
        st4.platformID = platform_id
        st4.platEncID = plat_enc_id
        st4.language = 0
        st4.cmap = dict(bmp)
        subtables.append(st4)
    for platform_id, plat_enc_id in ((0, 4), (3, 10)):
        st12 = cmap_format_12(12)
        st12.platformID = platform_id
        st12.platEncID = plat_enc_id
        st12.language = 0
        st12.cmap = dict(mapping)
        subtables.append(st12)
    cmap.tables = subtables
    font["cmap"] = cmap


def merge_composite_ttf(
    base_ttf_bytes: bytes,
    jp_donor_bytes: bytes,
    symbols_donor_bytes: bytes,
    *,
    jp_allowed_codepoints: Optional[set[int]] = None,
    load_fallback: Optional[Callable[[], bytes]] = None,
) -> tuple[bytes, int, list[list[int]]]:
    """Merge Nunito > JP > Symbols 2 > required gaps only, locking Nunito metrics."""
    from fontTools.ttLib import TTFont

    base = TTFont(io.BytesIO(base_ttf_bytes), recalcTimestamp=False)
    base_upem = int(base["head"].unitsPerEm)
    base_hhea = (base["hhea"].ascent, base["hhea"].descent, base["hhea"].lineGap)
    os2 = base["OS/2"]
    base_os2 = (
        os2.sTypoAscender,
        os2.sTypoDescender,
        os2.sTypoLineGap,
        os2.usWinAscent,
        os2.usWinDescent,
        os2.fsSelection,
    )

    base_cmap = dict(base.getBestCmap() or {})
    cap_height = getattr(os2, "sCapHeight", 0) or 0
    if cap_height <= 0 and ord("H") in base_cmap:
        g_h = base["glyf"][base_cmap[ord("H")]]
        g_h.recalcBounds(base["glyf"])
        cap_height = int(g_h.yMax)
    if cap_height <= 0:
        cap_height = 705
    space_adv = int(base["hmtx"].metrics.get(base_cmap.get(0x20, "space"), (260, 0))[0])

    jp_font = _prepare_donor_ttf(jp_donor_bytes, base_upem)
    sym_font = _prepare_donor_ttf(symbols_donor_bytes, base_upem)

    dst_glyf = base["glyf"]
    dst_hmtx = base["hmtx"].metrics
    dst_order = list(base.getGlyphOrder())
    merged_cmap: dict[int, str] = dict(base_cmap)

    # Priority 2: JP donor fills missing BMP codepoints (except calibrated ►).
    jp_cmap = jp_font.getBestCmap() or {}
    jp_copied: dict[str, str] = {}
    for cp in sorted(jp_cmap):
        if cp < 0x20 or cp > 0xFFFF or 0xD800 <= cp <= 0xDFFF or cp == 0xFFFD:
            continue
        if cp == CALIBRATED_ARROW_CP or cp in merged_cmap:
            continue
        if jp_allowed_codepoints is not None and cp not in jp_allowed_codepoints:
            continue
        gname = _copy_donor_glyph(jp_font, jp_cmap[cp], "jp_", dst_glyf, dst_hmtx, dst_order, jp_copied)
        merged_cmap[cp] = gname

    # Priority 3: Symbols 2 fills remaining missing BMP codepoints + calibrated ► (U+25BA).
    # Prefer equilateral ▶ (U+25B6) as the outline donor (native 0.866:1) over Noto Sans Symbols 2's
    # overly elongated U+25BA (1.92:1), falling back to JP U+25B6 or Symbols U+25BA if absent.
    sym_cmap = sym_font.getBestCmap() or {}
    sym_copied: dict[str, str] = {}
    if 0x25B6 in sym_cmap:
        arrow_donor_font, arrow_donor_gname = sym_font, sym_cmap[0x25B6]
    elif 0x25B6 in jp_cmap:
        arrow_donor_font, arrow_donor_gname = jp_font, jp_cmap[0x25B6]
    elif CALIBRATED_ARROW_CP in sym_cmap:
        arrow_donor_font, arrow_donor_gname = sym_font, sym_cmap[CALIBRATED_ARROW_CP]
    else:
        raise ValueError("Symbols donor missing required U+25B6/U+25BA (▶/►)")
    arrow_glyph, arrow_metric = _calibrate_arrow_glyph(
        arrow_donor_font, arrow_donor_gname, cap_height, space_adv, dst_glyf
    )
    arrow_name = "sym_u25BA_cal"
    dst_glyf[arrow_name] = arrow_glyph
    dst_hmtx[arrow_name] = arrow_metric
    dst_order.append(arrow_name)
    merged_cmap[CALIBRATED_ARROW_CP] = arrow_name

    for cp in sorted(sym_cmap):
        if cp < 0x20 or cp > 0xFFFF or 0xD800 <= cp <= 0xDFFF or cp == 0xFFFD:
            continue
        if cp == CALIBRATED_ARROW_CP or cp in merged_cmap:
            continue
        gname = _copy_donor_glyph(sym_font, sym_cmap[cp], "sym_", dst_glyf, dst_hmtx, dst_order, sym_copied)
        merged_cmap[cp] = gname

    # Some local JP faces and Symbols 2 both lack ♫. Keep ExtraBold compact
    # by importing only required gaps, never the fallback's full repertoire.
    gaps = sorted(set(REQUIRED_CODEPOINTS).difference(merged_cmap))
    if gaps and load_fallback is not None:
        fallback = _prepare_donor_ttf(load_fallback(), base_upem)
        fallback_cmap = fallback.getBestCmap() or {}
        fallback_copied: dict[str, str] = {}
        for cp in gaps:
            if cp in fallback_cmap:
                merged_cmap[cp] = _copy_donor_glyph(
                    fallback, fallback_cmap[cp], "fallback_", dst_glyf, dst_hmtx, dst_order, fallback_copied
                )

    if len(dst_order) > 65535:
        raise ValueError(f"Composite glyph count {len(dst_order)} exceeds TTF 65535 limit")

    base.setGlyphOrder(dst_order)
    base["maxp"].numGlyphs = len(dst_order)
    _rebuild_unicode_cmap(base, merged_cmap)

    if "DSIG" in base:
        del base["DSIG"]
    if "post" in base:
        base["post"].formatType = 2.0
        base["post"].extraNames = []
        base["post"].mapping = {}

    # Strictly lock Nunito vertical metrics and deterministic timestamps.
    base["head"].unitsPerEm = base_upem
    base["head"].created = _FIXED_SFNT_TIMESTAMP
    base["head"].modified = _FIXED_SFNT_TIMESTAMP
    base["hhea"].ascent, base["hhea"].descent, base["hhea"].lineGap = base_hhea
    (
        os2.sTypoAscender,
        os2.sTypoDescender,
        os2.sTypoLineGap,
        os2.usWinAscent,
        os2.usWinDescent,
        os2.fsSelection,
    ) = base_os2

    buf = io.BytesIO()
    base.save(buf, reorderTables=True)
    ttf_bytes = buf.getvalue()

    # Verify round-trip cmap and required corpus symbols.
    ranges = extract_bmp_cmap_ranges(ttf_bytes)
    covered = set()
    for lo, hi in ranges:
        covered.update(range(lo, hi + 1))
    missing = [f"U+{cp:04X}" for cp in REQUIRED_CODEPOINTS if cp not in covered]
    if missing:
        raise ValueError(f"Composite TTF missing required codepoints: {', '.join(missing)}")

    return ttf_bytes, len(dst_order), ranges


def build_composite_bundle(
    filename: str,
    source_bundle_bytes: bytes,
    jp_donor: ResolvedDonor,
    symbols_donor: ResolvedDonor,
    *,
    jp_allowed_codepoints: Optional[set[int]] = None,
) -> CompositeFontArtifact:
    """Build a Unity 6000 target-13 LZ4 composite font AssetBundle from audited Nunito + donors."""
    import UnityPy

    if filename not in NUNITO or hashlib.sha256(source_bundle_bytes).hexdigest() != NUNITO[filename][1]:
        raise ValueError(f"Unrecognized Windows Nunito source bundle: {filename}")

    env = UnityPy.load(source_bundle_bytes)
    assets, objects, trees = _validate(env, filename, 19)
    base_ttf_bytes = bytes(trees["Font"]["m_FontData"])

    donors = [jp_donor, symbols_donor]

    def load_mplus_fallback() -> bytes:
        weight = "extrabold" if filename == "font_nunitoextrabold.unity3d" else "bold"
        donor_id = f"mplus_rounded_1c_{weight}"
        resolve = symbols_donor.resolve_peer
        fallback = resolve(donor_id) if resolve else None
        if fallback is None:
            raise ValueError(
                f"--jp-donor needs pinned {donor_id} for missing required characters "
                "(supply --donor-fonts-dir or --fetch-font-donors)"
            )
        donors.append(fallback)
        return fallback.path.read_bytes()

    merged_ttf, glyph_count, ranges = merge_composite_ttf(
        base_ttf_bytes,
        jp_donor.path.read_bytes(),
        symbols_donor.path.read_bytes(),
        jp_allowed_codepoints=jp_allowed_codepoints,
        load_fallback=load_mplus_fallback if jp_donor.license == "PROPRIETARY-LOCAL" else None,
    )
    ttf_sha = hashlib.sha256(merged_ttf).hexdigest()

    # Rewrite SerializedFile to Android target 13 with Nunito Font fields preserved.
    assets._m_target_platform = 13
    del assets.externals[1:]
    font_tree = trees["Font"]
    font_tree["m_FontData"] = merged_ttf
    font_tree["m_FallbackFonts"] = []

    bundle_tree = trees["AssetBundle"]
    bundle_tree["m_Name"] = bundle_tree["m_AssetBundleName"] = filename
    bundle_tree["m_Dependencies"] = []
    del bundle_tree["m_PreloadTable"][4:]
    for _, item in bundle_tree["m_Container"]:
        item["preloadSize"] = len(bundle_tree["m_PreloadTable"])

    for kind in ("Font", "AssetBundle"):
        objects[kind].save_typetree(trees[kind])

    result = env.file.save(packer="lz4")

    # Strict round-trip verification.
    reopened = UnityPy.load(result)
    re_asset, = reopened.assets
    if int(re_asset.target_platform) != 13:
        raise ValueError(f"Composite bundle '{filename}' target_platform={re_asset.target_platform}, expected 13")
    if [e.path for e in re_asset.externals] != ["Library/unity default resources"]:
        raise ValueError(f"Composite bundle '{filename}' has unexpected externals")
    re_trees = {o.type.name: o.read_typetree() for o in re_asset.objects.values()}
    re_font, re_bundle = re_trees["Font"], re_trees["AssetBundle"]
    if re_font["m_Name"] != NUNITO[filename][0]:
        raise ValueError(f"Composite bundle '{filename}' m_Name mismatch")
    if hashlib.sha256(bytes(re_font["m_FontData"])).hexdigest() != ttf_sha:
        raise ValueError(f"Composite bundle '{filename}' TTF digest changed on round-trip")
    if re_font["m_FallbackFonts"] or re_bundle["m_Dependencies"]:
        raise ValueError(f"Composite bundle '{filename}' retained fallback/dependency references")
    if re_bundle["m_Name"] != filename or re_bundle["m_AssetBundleName"] != filename:
        raise ValueError(f"Composite bundle '{filename}' internal AssetBundle name mismatch")

    bundle_sha = hashlib.sha256(result).hexdigest()
    lic = "+".join(dict.fromkeys(d.license for d in donors))
    return CompositeFontArtifact(
        filename=filename,
        bundle_bytes=result,
        bundle_sha256=bundle_sha,
        ttf_sha256=ttf_sha,
        glyph_count=glyph_count,
        donors=tuple(d.donor_id for d in donors),
        license=lic,
        ranges=ranges,
    )
