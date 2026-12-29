#!/usr/bin/env python3
"""Announce a published Eris manifest. Preview offline with --dry-run --date YYYY-MM-DD."""

import argparse
import hashlib
import http.client
import json
import os
import re
import sys
from datetime import date, datetime, timedelta, timezone
from pathlib import Path

CATALOG = Path(__file__).with_name("eris_greetings.json")
RELEASES = "https://github.com/ImaterialC/Eris-Release/releases/tag/"
# Public copy of patcher/app/src/main/res/mipmap-xxxhdpi/ic_launcher.png
AVATAR = (
    "https://raw.githubusercontent.com/ImaterialC/Eris-Release/"
    "edac40a319db2083d130d37aeaf02e23ee2967f8/assets/eris-avatar.png"
)
JST = timezone(timedelta(hours=9))
COLORS = {"nightly": 0x8874CB, "stable": 0xDE638E, "pack": 0x38A893, "lean": 0x38A893}


def decimal(value: object) -> str:
    if type(value) not in (int, str) or not re.fullmatch(r"[1-9][0-9]{0,18}", str(value)):
        raise ValueError("Expected a positive decimal release number")
    return str(value)


def release_info(manifest: dict) -> tuple[str, str, str, str]:
    """Allow only public tags and numeric metadata. Never interpolate notes or URLs."""
    if "capabilities" in manifest:
        caps = manifest["capabilities"]
        truth = decimal(caps["truth_version"])
        if caps["full_stories"] is True:
            count = int(decimal(caps["android_story_bundles"]))
            return (
                "pack", "pack-en-latest", "Project Eris · EN Pack · Full Stories",
                f"{count:,} Android story bundles · JP TruthVersion {truth}",
            )
        if caps["full_stories"] is False:
            return (
                "lean", "pack-en-latest", "Project Eris · EN Pack · Lean",
                f"No story bundles · JP TruthVersion {truth}",
            )
        raise ValueError("Unknown story coverage")

    kind, tag = manifest["channel"], manifest["tag"]
    if kind == "nightly" and tag == "nightly":
        title = "Project Eris · Nightly"
    elif kind == "stable" and re.fullmatch(r"v[A-Za-z0-9._-]{0,127}", tag):
        label = "Prerelease" if "-" in tag else "Stable"
        title = f"Project Eris · {label} · {tag}"
    else:
        raise ValueError("Unexpected release channel or tag")
    code = decimal(manifest["app"]["version_code"])
    return kind, tag, title, f"Build {code} · Senbei & AGPL-free APKs · arm64 runtime · CLI"


def pick(lines: list[str], key: str, turn: int) -> str:
    # Keep a stable shuffled order. Adjacent runs, adjacent dates, or both
    # advance by 1, 1 or 2 slots respectively, even on fresh runners.
    if len(lines) < 3 or len(set(lines)) != len(lines):
        raise ValueError("Each rotation needs at least three distinct lines")
    deck = sorted(lines, key=lambda s: hashlib.sha256(f"{key}\n{s}".encode()).digest())
    return deck[turn % len(deck)]


def greeting(data: dict, day: date, turn: int) -> str:
    # Eris's birthday takes priority on Feb 14–16. Its lines include the overlapping holidays.
    for name, birthday in data["Birthdays"].items():
        delta = (day - date.fromisoformat(f"{day.year}-{birthday['Date']}")).days
        if -1 <= delta <= 1:
            phase = ("LinesBefore", "Lines", "LinesAfter")[delta + 1]
            return pick(birthday[phase], name + phase, turn)

    stamp = day.strftime("%m-%d")
    for name, event in data["Calendar"].items():
        if event["Start"] <= stamp <= event["End"]:
            return pick(event["Lines"], name, turn)

    season = ("Winter", "Spring", "Summer", "Autumn")[day.month % 12 // 3]
    # An odd cycle mixes both pools even on a daily schedule (+2 per day).
    cycle, slot = divmod(turn, 5)
    if slot % 2:
        return pick(data["Seasons"][season], season, cycle * 2 + slot // 2)
    return pick(data["Default"], "Default", cycle * 3 + slot // 2)


def payload(manifest: dict, day: date, run: int) -> dict:
    kind, tag, title, details = release_info(manifest)
    data = json.loads(CATALOG.read_text(encoding="utf-8"))
    # Each workflow has one run counter shared by both of its release types.
    turn = day.toordinal() + run + (3 if kind in ("pack", "lean") else 0)
    content = greeting(data, day, turn)
    description = pick(data["Context"][kind], kind, turn)

    # A single embed. The three caps also keep the aggregate below 6,000.
    for value, limit in ((content, 2000), (title, 256), (description, 4096), (details, 1024)):
        if not value.strip() or len(value.encode("utf-16-le")) // 2 > limit:
            raise ValueError("Empty or oversized Discord text")
        if re.search(r"https?://|www\.|discord\.gg/|github\.com/", value, re.I):
            raise ValueError("Unexpected link in announcement text")

    return {
        "username": "Eris",
        "avatar_url": AVATAR,
        "allowed_mentions": {"parse": []},
        "content": content,
        "embeds": [{
            "color": COLORS[kind],
            "title": title,
            "url": RELEASES + tag,
            "description": description,
            "footer": {"text": details},
        }],
    }


def post(webhook: str, message: dict) -> None:
    # Use a fixed host, no redirects or retries, and no response text in logs.
    match = re.fullmatch(
        r"https://discord\.com(/api/(?:v[0-9]+/)?webhooks/[0-9]+/[\w.-]+)", webhook, re.ASCII
    )
    if not match:
        print("::warning::Invalid private Discord webhook. Announcement skipped.")
        return
    conn = http.client.HTTPSConnection("discord.com", timeout=10)
    try:
        conn.request(
            "POST", match[1] + "?wait=true", json.dumps(message).encode(),
            {"Content-Type": "application/json", "User-Agent": "ProjectEris/1.0"},
        )
        status = conn.getresponse().status
        if not 200 <= status < 300:
            print(f"::warning::Private Discord announcement failed (HTTP {status}).")
    except (OSError, http.client.HTTPException):
        print("::warning::Private Discord announcement failed (network error).")
    finally:
        conn.close()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", required=True, help="eris-release.json or eris-pack.json, or - for stdin")
    parser.add_argument("--dry-run", action="store_true", help="Print JSON without accessing the webhook")
    parser.add_argument("--date", type=date.fromisoformat, help="Override the JST calendar date")
    parser.add_argument("--run-number", type=int, help="Override GITHUB_RUN_NUMBER for previews")
    args = parser.parse_args()
    if not args.dry_run:
        webhook = os.environ.get("ERIS_DISCORD_WEBHOOK_PRIVATE", "").strip()
        if not webhook:
            print("::notice::Private Discord webhook unset. Announcement skipped.")
            return

    try:
        manifest = json.load(sys.stdin) if args.manifest == "-" else json.loads(Path(args.manifest).read_bytes())
        day = args.date or datetime.now(JST).date()
        run = args.run_number if args.run_number is not None else int(os.environ.get("GITHUB_RUN_NUMBER", "1"))
        message = payload(manifest, day, run)
        if args.dry_run:
            print(json.dumps(message, ensure_ascii=False, indent=2))
        else:
            post(webhook, message)
    except Exception:
        # Even malformed inputs or transport exceptions can contain private data.
        if args.dry_run:
            raise
        print("::warning::Could not prepare or deliver the private Discord announcement.")


if __name__ == "__main__":
    main()
