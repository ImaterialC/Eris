"""Versioned MasterDB evidence and physical-to-logical resolution."""
from __future__ import annotations

import hashlib
import json
import logging
import re
import sqlite3
from collections import Counter, defaultdict
from contextlib import closing
from dataclasses import dataclass
from itertools import groupby
from pathlib import Path
from tempfile import NamedTemporaryFile

from .guards import contains_japanese

DATA = Path(__file__).resolve().parents[1] / "data"
BASE = DATA / "master_queries.json"
CAT = DATA / "master_anchors.json"
HASH = re.compile(r"[A-Za-z][A-Za-z0-9]*_[0-9a-f]{64}")
NAME = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
log = logging.getLogger(__name__)


def unique(items):
    result = {}
    for k, v in items:
        if k in result:
            raise ValueError("Duplicate MasterDB JSON key")
        result[k] = v
    return result


def load(path):
    return json.loads(path.read_text(encoding="utf8"), object_pairs_hook=unique)


def sha(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1048576), b""):
            h.update(chunk)
    return h.hexdigest()


def definitions(queries):
    owners = {}
    for n, q in queries.items():
        if not NAME.fullmatch(n) or not isinstance(q, dict):
            raise ValueError("Invalid MasterDB definition")
        size = None
        for item in [q, *q.get("_extras", [])]:
            t = item.get("hash")
            flag = item.get("is_composite", False)
            if not isinstance(t, str) or not HASH.fullmatch(t) or type(flag) is not bool:
                raise ValueError(f"Invalid hash or composite flag for {n}")
            if flag != q.get("is_composite", False):
                raise ValueError(f"Incompatible key layout for {n}")
            fields = projection_fields(item["query"], t, flag)
            if size is not None and len(fields) != size:
                raise ValueError(f"Changed logical projection size for {n}")
            size = len(fields)
            spec = (n, flag, item["query"])
            if owners.setdefault(t, spec) != spec:
                raise ValueError(f"Conflicting definitions for {t}")
    return owners


def connect(path):
    with path.open("rb") as stream:
        if stream.read(16) != b"SQLite format 3\0":
            raise ValueError("Expected SQLite MasterDB")
    return sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True)


def quote(s):
    return '"' + s.replace('"', '""') + '"'


def schema(db, t):
    fields = list(db.execute("PRAGMA table_info(" + quote(t) + ")"))
    pk = sorted((r for r in fields if r[5]), key=lambda r: r[5])
    return [r[1] for r in fields], [r[0] for r in pk], [r[2].upper() for r in pk]


def projection_fields(sql, t, flag):
    parts = re.fullmatch(r"\s*SELECT\s+(.+?)\s+FROM\s+(.+?)\s*;?\s*", sql, re.I | re.S)
    if not parts:
        raise ValueError(f"Expected simple SELECT for {t}")

    def ident(s):
        s = s.strip()
        if s[:1] in ('"', '`', '[') and s[-1] == { '[': ']' }.get(s[0], s[0]):
            s = s[1:-1]
        if not re.fullmatch("[a-zA-Z0-9_]+", s):
            raise ValueError(f"Invalid projection for {t}")
        return s

    if ident(parts[2]) != t:
        raise ValueError(f"FROM mismatch for {t}")
    selected = [ident(s) for s in parts[1].split(",")]
    if len(selected) <= flag or len(set(selected)) != len(selected):
        raise ValueError(f"Invalid key projection for {t}")
    return selected


def projection(sql, t, cols, flag):
    return [cols.index(s) for s in projection_fields(sql, t, flag)]


def token(v, seen=None):
    if isinstance(v, (str, bytes)):
        tag = "s" if isinstance(v, str) else "b"
        full = hashlib.sha256(v.encode() if tag == "s" else v).hexdigest()
        short = tag + full[:16]
        if seen is not None and seen.setdefault(short, full) != full:
            raise ValueError("MasterDB fingerprint collision")
        return short
    return "n" if v is None else "i" + str(v) if isinstance(v, int) else "r" + v.hex()


def sample(rows):
    return [rows[i] for i in sorted({round(j * (len(rows)-1) / 7) for j in range(8)})]


def generate_master_anchors(path, out, extra=None):
    source = extra or BASE
    if out.resolve() in {path.resolve(), source.resolve(), BASE.resolve()} or (extra and out.resolve() == CAT.resolve()):
        raise ValueError("Refusing to replace an input or overwrite base with supplement")
    catalog = dict(version=1, digest="sha256-16hex", db=sha(path), queries=sha(source), tables={})
    supplied = load(source)
    if extra:
        baseline = load(BASE)
        owners = definitions(baseline)
        for t, spec in definitions(supplied).items():
            n, flag, sql = spec
            if t in owners and owners[t] != spec:
                raise ValueError(f"Conflicting projection for {t}")
            if n in baseline and flag != baseline[n].get("is_composite", False):
                raise ValueError(f"Incompatible key layout for {n}")
    missing, empty, seen = [], [], {}
    with closing(connect(path)) as db:
        for t, (n, flag, sql) in definitions(supplied).items():
            cols, pk, types = schema(db, t)
            if not cols:
                missing.append(n)
                continue
            order = projection(sql, t, cols, flag)
            stmt = "SELECT * FROM " + quote(t)
            if pk:
                stmt += " ORDER BY " + ",".join(str(i+1) for i in pk)
            rows = list(db.execute(stmt))
            jp = {}
            for i, idx in enumerate(order):
                hits = [k for k, r in enumerate(rows)
                        if isinstance(r[idx], str) and contains_japanese(r[idx])]
                if hits:
                    jp[str(i)] = sample(hits)
            if not jp:
                empty.append(n)
                continue
            if not pk:
                raise ValueError(f"No PK for {n}")
            keys = {str(i): sample(range(len(rows))) for i in range(1+flag) if order[i] not in pk}
            indices = sorted(set().union(*jp.values(), *keys.values()))
            by_index = {j: i for i, j in enumerate(indices)}

            def probes(groups):
                return {i: [[by_index[j], token(rows[j][order[int(i)]], seen)] for j in js]
                        for i, js in groups.items()}

            evidence = []
            for j in indices:
                row = rows[j]
                evidence.append([[token(row[k], seen) for k in pk],
                                 sorted(token(v, seen) for v in row)])
            catalog["tables"][n] = dict(flag=flag, width=len(cols), size=len(order), types=types,
                ranks={str(i): pk.index(k) for i,k in enumerate(order) if k in pk},
                rows=evidence, jp=probes(jp), keys=probes(keys))
    if not catalog["tables"] or (missing and not extra):
        raise ValueError(f"Insufficient seed projections ({len(missing)} absent)")
    out.parent.mkdir(parents=True, exist_ok=True)
    with NamedTemporaryFile("w", dir=out.parent, delete=False, encoding="utf8", newline="\n") as f:
        json.dump(catalog, f, sort_keys=True, separators=(",", ":"))
        f.write("\n")
    tmp = Path(f.name)
    try:
        read_catalog(tmp)
        tmp.replace(out)
    finally:
        tmp.unlink(missing_ok=True)
    return dict(generated=len(catalog["tables"]), absent=missing, empty=empty)


def read_catalog(path):
    data = load(path)
    if type(data["version"]) is not int or data["version"] != 1 or data["digest"] != "sha256-16hex" or not data["tables"]:
        raise ValueError("Unsupported or empty MasterDB catalog")
    if any(not re.fullmatch("[a-f0-9]{64}", data[k]) for k in ("db", "queries")):
        raise ValueError("Invalid catalog provenance")
    for n, a in data["tables"].items():
        def valid(v):
            return re.fullmatch(r"n|i-?\d+|[sb][a-f0-9]{16}|r-?0x[0-9a-f.]+p[+-]\d+", v)
        if not NAME.fullmatch(n) or type(a["flag"]) is not bool or not a["jp"] or not a["types"]:
            raise ValueError("Invalid anchor definition")
        if (type(a["size"]) is not int or type(a["width"]) is not int
                or not int(a["flag"]) < a["size"] <= a["width"]
                or not isinstance(a["types"], list) or not all(isinstance(t, str) for t in a["types"])
                or len(set(a["ranks"].values())) != len(a["ranks"])
                or len({tuple(key) for key, _ in a["rows"]}) != len(a["rows"])):
            raise ValueError(f"Invalid catalog layout for {n}")
        for key, bag in a["rows"]:
            if len(key)!=len(a["types"]) or len(bag)!=a["width"] or not all(map(valid, key+bag)):
                raise ValueError(f"Malformed evidence for {n}")
        for section in ("jp", "keys"):
            for i, pairs in a[section].items():
                if (str(int(i)) != i or not 0 <= int(i) < a["size"]
                        or not 1 <= len(pairs) <= 8 or len({j for j, _ in pairs}) != len(pairs)
                        or (section == "keys" and (i in a["ranks"] or int(i) > int(a["flag"])))):
                    raise ValueError(f"Invalid probes for {n}")
                for j, value in pairs:
                    if (type(j) is not int or not 0 <= j < len(a["rows"]) or not valid(value)
                            or (section == "jp" and not value.startswith("s"))
                            or value not in a["rows"][j][1]):
                        raise ValueError(f"Invalid sample for {n}")
        for i, rank in a["ranks"].items():
            if (str(int(i)) != i or not 0 <= int(i) < a["size"]
                    or type(rank) is not int or not 0 <= rank < len(a["types"])):
                raise ValueError(f"Invalid PK rank for {n}")
        if any(str(i) not in a["ranks"] and str(i) not in a["keys"] for i in range(1+a["flag"])):
            raise ValueError(f"Missing key probes for {n}")
    return data


@dataclass
class MasterExtractionResult:
    dumped_master: dict
    resolved_hashes: dict
    diagnostics: dict


def entry(name, flag):
    return {"table_name": name, "is_composite_pk": flag}


def _evaluate(a, pk, vectors, aligned, hits, failures):
    positions = {int(i): pk[r] for i, r in a["ranks"].items()}
    used = set(positions.values())
    for section in ("keys", "jp"):
        for pos, pairs in a[section].items():
            i = int(pos)
            votes = Counter()
            for j, v in pairs:
                row = aligned.get(tuple(a["rows"][j][0]), ())
                for col, actual in enumerate(row):
                    if actual == v and (col not in pk or positions.get(i) == col):
                        votes[col] += 1
            best = max(votes.values(), default=0)
            failures["position"] = i
            failures["votes"] = [best, len(pairs)]
            if best * 2 <= len(pairs):
                return None
            choices = sorted(k for k, count in votes.items() if count == best)
            if i in positions:
                if positions[i] not in choices:
                    return None
                continue
            if len(choices)>1 and any(vectors[k] != vectors[choices[0]] for k in choices[1:]):
                return None
            col = next((k for k in choices if k not in used), None)
            if col is None:
                return None
            positions[i] = col
            used.add(col)
    probes = {(j,v) for pairs in a["jp"].values() for j,v in pairs}
    matched = total = 0
    for j in {j for j,_ in probes}:
        key, bag = a["rows"][j]
        total += len(bag)
        matched += (Counter(bag) & Counter(aligned.get(tuple(key), ()))).total()
    failures.clear()
    failures["reason"] = "row_support"
    failures["row_support"] = matched / total
    if matched < 0.75 * total:
        return None
    return (len(hits) / len(probes), matched / total), positions


def _signature(rows, pk):
    # Encode each typed cell with its length, in declared PK order.
    vectors = None
    for row in rows:
        if vectors is None:
            vectors = [hashlib.sha256() for _ in row]
        for h, v in zip(vectors, row):
            data = repr(v).encode()
            h.update(len(data).to_bytes(8, "big"))
            h.update(data)
    return [(pk.index(i) if i in pk else -1, h.digest())
            for i, h in enumerate(vectors or ())]


def resolve(db, queries, extra, report):
    exact = definitions(queries)
    flags = {n: flag for n, flag, _ in exact.values()}
    anchors = []
    layouts = {}
    index = defaultdict(list)
    for path in ([CAT, extra] if extra else [CAT]):
        cat = read_catalog(path)
        report["catalogs"].append(sha(path))
        for n, a in cat["tables"].items():
            if flags.setdefault(n, a["flag"]) != a["flag"]:
                raise ValueError(f"Conflicting flags for {n}")
            layout = (a["size"], a["ranks"], a["types"])
            if layouts.setdefault(n, layout) != layout:
                raise ValueError(f"Incompatible catalog projection for {n}")
            idx = len(anchors)
            anchors.append((n, a))
            for pairs in a["jp"].values():
                for j, v in pairs:
                    index[tuple(a["rows"][j][0]), v].append((idx, j))

    weights = {pair: 1 / len({anchors[idx][0] for idx, _ in refs})
               for pair, refs in index.items()}
    sampled = {tuple(key) for _, a in anchors for key, _ in a["rows"]}
    tables = {t for t, in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
    groups = defaultdict(list)
    signatures = {}
    candidates = set()
    unresolved = set()
    for t in sorted(tables):
        if not HASH.fullmatch(t):
            continue
        cols, pk, types = schema(db, t)
        stmt = "SELECT * FROM " + quote(t)
        if pk:
            stmt += " ORDER BY " + ",".join(str(i+1) for i in pk)
        if t in exact:
            n, _, sql = exact[t]
            positions = dict(enumerate(projection(sql, t, cols, flags[n])))
            if n in layouts and len(positions) != layouts[n][0]:
                raise ValueError(f"Changed projection size for {n}")
            report["exact"] += 1
            if n in layouts:
                signatures[t] = sorted(_signature(db.execute(stmt), pk))
        else:
            hits = defaultdict(set)
            aligned = {}
            has_jp = False

            def scan():
                nonlocal has_jp
                for row in db.execute(stmt):
                    key = tuple(token(row[k]) for k in pk)
                    if key in sampled:
                        aligned[key] = tuple(map(token, row))
                    for v in row:
                        if isinstance(v, str) and contains_japanese(v):
                            has_jp = True
                            digest = token(v)
                            for idx, j in index.get((key, digest), ()):
                                hits[idx].add((j, digest))
                    yield row

            vectors = _signature(scan(), pk)
            if not has_jp:
                continue
            if not hits:
                unresolved.add(t)
                continue

            def priority(idx):
                a = anchors[idx][1]
                return -sum(weights[tuple(a["rows"][j][0]), v] for j, v in sorted(hits[idx]))

            scores = {}
            conflicts = set()
            for idx in sorted(hits, key=priority):
                name, a = anchors[idx]
                if a["types"] != types:
                    report["failed_probes"].setdefault(t, []).append(
                        {"name": name, "reason": "pk_layout"})
                    continue
                failures = {"reason": "column_support"}
                edge = _evaluate(a, pk, vectors, aligned, hits[idx], failures)
                if not edge:
                    report["failed_probes"].setdefault(t, []).append(dict(failures, name=name))
                    continue
                candidates.add(name)
                if name in scores:
                    if scores[name][1] != edge[1]:
                        conflicts.add(name)
                    old = scores[name][0]
                    if (old[0] - edge[0][0]) * (old[1] - edge[0][1]) < 0:
                        conflicts.add(name)
                    if old >= edge[0]:
                        continue
                scores[name] = edge
            if not scores:
                unresolved.add(t)
                continue
            winners = [name for name, ((h,r), _) in scores.items()
                       if all(other == name or (h > x and r > y)
                              for other, ((x,y), _) in scores.items())]
            if conflicts or len(winners) != 1:
                report["ambiguous"][t] = {k: v[0] for k,v in scores.items()}
                continue
            n = winners[0]
            positions = scores[n][1]
            signatures[t] = sorted(vectors)
        groups[n].append((t, positions))

    controls = {n for n,g in groups.items() if len(g)==2 and g[0][0] in signatures
                and signatures[g[0][0]] == signatures.get(g[1][0])}
    report.update(control_pairs=sorted(controls), candidates=len(candidates),
                  unresolved_jp=sorted(unresolved))
    supported = {name for name,_ in anchors}
    for n, group in sorted(groups.items()):
        required = set().union(*(set(a["jp"]) for name, a in anchors if name == n))
        for t, positions in group:
            missing = sorted(int(i) for i in required if int(i) not in positions)
            if missing:
                report["missing_columns"][t] = missing
        overlap = len(controls - {n}) >= 2
        if len(group)>2 or (len(group)==2 and not overlap and any(t not in exact for t,_ in group)):
            report["disputed"][n] = [t for t,_ in group]
            group = [(t,p) for t,p in group if t in exact]
        if overlap and len(group)==1 and n in supported:
            report["partial"].append(n)
        for t, positions in group:
            report["inferred"] += int(t not in exact)
            yield t, n, flags[n], positions
    for n in sorted((tables & flags.keys()) - groups.keys()):
        log.warning("Plaintext MasterDB table %s assumes client column order", n)
        report["plain"] += 1
        yield n, n, flags[n], dict(enumerate(range(len(schema(db,n)[0]))))


def _integer(v):
    if isinstance(v, str) and re.fullmatch(r"0|-?[1-9][0-9]{0,9}", v):
        v = int(v)
    return v if type(v) is int and -(2**31) <= v < 2**31 else None


def extract(path, queries, extra=None):
    report = dict(db_sha256=sha(path), catalogs=[], exact=0, inferred=0, plain=0, ambiguous={},
                  failed_probes={}, missing_columns={}, disputed={}, partial=[], aliases={}, rejected_keys=Counter(),
                  zero_second=Counter(), suppressed=Counter())
    resolved = {}
    dump = {}
    conflict = object()
    with closing(connect(path)) as db:
        aliases = resolve(db, queries, extra, report)
        for n, group in groupby(aliases, key=lambda alias: alias[1]):
            cells = {}
            for t,n,flag,positions in group:
                if t != n:
                    resolved[t] = entry(n, flag)
                    report["aliases"].setdefault(n, []).append(t)
                for row in db.execute("SELECT * FROM " + quote(t)):
                    first = _integer(row[positions[0]]) if 0 in positions else None
                    second = _integer(row[positions[1]]) if flag and 1 in positions else None
                    if first is None or first <= 0 or (flag and second is None):
                        report["rejected_keys"][n] += 1
                        continue
                    if second == 0:
                        report["zero_second"][n] += 1
                    key = f"{first}_{second}" if flag else str(first)
                    for i, col in positions.items():
                        if i <= int(flag) or (n == "unit_data" and i == 2):
                            continue
                        slot = key, str(i)
                        value = row[col]
                        old = cells.setdefault(slot, value)
                        if old is not conflict and (type(old) != type(value) or old != value):
                            report["suppressed"][n] += 1
                            cells[slot] = conflict
            for (key,i), value in sorted(cells.items()):
                if isinstance(value, str) and contains_japanese(value):
                    dump.setdefault(n, {}).setdefault(key, {})[i] = value
    report.update(active_hashes=len(resolved), accepted=len(report["aliases"]))
    return MasterExtractionResult(dump, resolved, report)
