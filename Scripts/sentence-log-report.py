#!/usr/bin/env python3
"""Summarise the opt-in sentence log per build, or export it as a gold set.

Only dev-install builds (Scripts/dev-install-local.sh) keep this log.
"""
import argparse
import json
import sqlite3
import sys
from collections import defaultdict
from datetime import datetime
from pathlib import Path

DEFAULT_DB = Path.home() / "Library/Application Support/ChiaKey/TypingSentenceLog.db"


def is_syllable(reading):
    return len(reading) == 2 and not reading.startswith("_")


# One character per reading, or None where a word's text does not split evenly.
def per_reading(words):
    readings, chars = [], []
    for word in words:
        text = list(word["t"])
        readings += word["r"]
        if len(text) == len(word["r"]):
            chars += text
        else:
            chars += [None] * len(word["r"])
    return readings, chars


def load(path, since, until, build):
    db = sqlite3.connect(f"{Path(path).resolve().as_uri()}?mode=ro", uri=True)
    rows = db.execute("SELECT time, build, committed, shown, picks FROM sentences "
                      "ORDER BY time").fetchall()
    db.close()
    for time, row_build, committed, shown, picks in rows:
        if since and time < since or until and time >= until:
            continue
        if build and row_build != build:
            continue
        yield {
            "time": time, "build": row_build or "?",
            "committed": json.loads(committed),
            "shown": json.loads(shown) if shown else None,
            "picks": json.loads(picks) if picks else [],
        }


def summary(records, out):
    builds = defaultdict(lambda: defaultdict(int))
    for record in records:
        stats = builds[record["build"]]
        readings, committed = per_reading(record["committed"])
        stats["first"] = stats["first"] or record["time"]
        stats["last"] = record["time"]
        stats["sentences"] += 1
        stats["syllables"] += sum(1 for r in readings if is_syllable(r))
        stats["picks"] += sum(1 for p in record["picks"] if p["kind"] == "candidate")
        if not any(p["kind"] == "candidate" for p in record["picks"]):
            stats["right first time"] += 1
        shown = committed
        if record["shown"] is not None:
            shown_readings, shown = per_reading(record["shown"])
            if shown_readings != readings:
                stats["edited"] += 1
                continue
        for reading, a, b in zip(readings, shown, committed):
            if is_syllable(reading) and a is not None and b is not None:
                stats["compared"] += 1
                stats["wrong"] += a != b

    if not builds:
        print("No sentences recorded yet.", file=out)
    for build, s in sorted(builds.items(), key=lambda item: item[1]["first"]):
        span = " to ".join(datetime.fromtimestamp(t).strftime("%m-%d %H:%M")
                           for t in (s["first"], s["last"]))
        per_mille = s["picks"] * 1000 / s["syllables"] if s["syllables"] else 0
        cer = f"{s['wrong'] * 100 / s['compared']:.2f}%" if s["compared"] else "-"
        print(f"== {build} ({span}) ==", file=out)
        print(f"sentences {s['sentences']}, syllables {s['syllables']}, "
              f"picks {s['picks']} ({per_mille:.1f}/1000), "
              f"right first time {s['right first time'] * 100 / s['sentences']:.1f}%, "
              f"wrong before picks {cer} of {s['compared']} "
              f"({s['edited']} sentence(s) edited past comparing)", file=out)


# The committed text stands in for the answer; only plain syllable runs replay.
def gold(records, out, min_syllables):
    rows = 0
    for record in records:
        readings, chars = per_reading(record["committed"])
        run = []
        for reading, char in zip(readings + [""], chars + [None]):
            if is_syllable(reading) and char is not None:
                run.append((reading, char))
                continue
            if len(run) >= min_syllables:
                print(" ".join(r for r, _ in run) + "\t" + "".join(c for _, c in run) + "\t0",
                      file=out)
                rows += 1
            run = []
    return rows


def day(value):
    return int(datetime.strptime(value, "%Y-%m-%d").timestamp())


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("db", nargs="?", type=Path, default=DEFAULT_DB)
    parser.add_argument("--since", type=day, help="YYYY-MM-DD, local time")
    parser.add_argument("--until", type=day, help="YYYY-MM-DD, local time, exclusive")
    parser.add_argument("--build", help="only rows from this build")
    parser.add_argument("--gold", type=Path, help="write a WalkerGoldSet TSV here instead")
    parser.add_argument("--min-syllables", type=int, default=2)
    args = parser.parse_args(argv)
    if not args.db.exists():
        print(f"{args.db} not found. Enable it with:\n"
              "  plutil -replace TypingSentenceLog -string true "
              "~/Library/Preferences/com.chiakey.ChiaKey.SmartMandarin.plist",
              file=sys.stderr)
        return 1
    # opening the gold file truncates it before the log is read
    if args.gold and args.gold.exists() and args.gold.samefile(args.db):
        print(f"{args.gold} is the sentence log itself", file=sys.stderr)
        return 1
    records = load(args.db, args.since, args.until, args.build)
    if args.gold:
        with open(args.gold, "w") as out:
            print(f"{gold(records, out, args.min_syllables)} rows written to {args.gold}")
    else:
        summary(records, sys.stdout)
    return 0


if __name__ == "__main__":
    sys.exit(main())
