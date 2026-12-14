#!/usr/bin/env python3
"""Summarise the opt-in typing repair log Smart Mandarin keeps locally.

Only dev-install builds (Scripts/dev-install-local.sh) keep this log.
"""
import argparse
import sqlite3
import sys
from collections import defaultdict
from pathlib import Path

DATA = Path.home() / "Library/Application Support/ChiaKey"
DEFAULT_DB = DATA / "TypingRepairLog.db"
DEFAULT_USER_DB = DATA / "SmartMandarinUserData.db"
DEFAULT_LEXICON = DATA / "Lexicons/active/ChiaKeySource.db"
ROWS = ("1234567890-", "qwertyuiop", "asdfghjkl;", "zxcvbnm,./")
POSITIONS = {key: (row, col) for row, keys in enumerate(ROWS) for col, key in enumerate(keys)}
FINGERS = ("1qaz", "2wsx", "3edc", "45rtfgvb", "67yuhjnm", "8ik,", "9ol.", "0p;/-")
FINGER_OF = {key: finger for finger, keys in enumerate(FINGERS) for key in keys}
CONSONANTS = " ㄅㄆㄇㄈㄉㄊㄋㄌㄍㄎㄏㄐㄑㄒㄓㄔㄕㄖㄗㄘㄙ"
MIDDLE_VOWELS = " ㄧㄨㄩ"
VOWELS = " ㄚㄛㄜㄝㄞㄟㄠㄡㄢㄣㄤㄥㄦ"
TONES = ("", "ˊ", "ˇ", "ˋ", "˙")
LATE_OVERWRITES = ("overwrite.kept.late", "overwrite.repaired.late")


def connect(path):
    return sqlite3.connect(f"{Path(path).resolve().as_uri()}?mode=ro", uri=True)


def fetch(path):
    db = connect(path)
    rows = db.execute(
        "SELECT layout, kind, typed, intended, typed_label, intended_label, count "
        "FROM typing_repair_stats"
    ).fetchall()
    db.close()
    return rows


# The log keeps running totals only, so a period is the log minus a copy taken
# when it began.
def load(path, baseline=None):
    before = {}
    if baseline:
        before = {row[:4]: int(row[6]) for row in fetch(baseline)}
    layouts = defaultdict(list)
    for layout, kind, typed, intended, typed_label, intended_label, count in fetch(path):
        count = int(count) - before.get((layout, kind, typed, intended), 0)
        if count <= 0:
            continue
        layouts[layout].append({
            "kind": kind, "typed": typed, "intended": intended,
            "typed_label": typed_label or typed, "intended_label": intended_label or intended,
            "count": count,
        })
    return layouts


def total(rows, kind):
    return sum(r["count"] for r in rows if r["kind"] == kind)


def key_name(label, key):
    if key == " ":
        return "␣"
    return f"{label}({key})" if label and label != key else key


# Rows are staggered right, so a key touches c and c+1 above, c-1 and c below.
def adjacent(a, b):
    if a not in POSITIONS or b not in POSITIONS:
        return False
    (ra, ca), (rb, cb) = POSITIONS[a], POSITIONS[b]
    if ra == rb:
        return abs(ca - cb) == 1
    if rb == ra - 1:
        return cb - ca in (0, 1)
    if rb == ra + 1:
        return ca - cb in (0, 1)
    return False


def same_finger(a, b):
    return a in FINGER_OF and FINGER_OF.get(a) == FINGER_OF.get(b)


def per_mille(count, base):
    return f"{count * 1000 / base:.1f}" if base else "-"


def edit_distance(a, b):
    row = list(range(len(b) + 1))
    for i, x in enumerate(a, 1):
        diagonal, row[0] = row[0], i
        for j, y in enumerate(b, 1):
            diagonal, row[j] = row[j], min(row[j] + 1, row[j - 1] + 1, diagonal + (x != y))
    return row[-1]


def slips_of(rows):
    merged = defaultdict(lambda: {"count": 0, "fixed": 0, "back": 0})
    for r in rows:
        # Typing the right component over a wrong one, never deleting it,
        # means the displaced key was the slip.
        if r["kind"] == "overwrite.kept":
            typed, intended = r["intended"], r["typed"]
            labels = r["intended_label"], r["typed_label"]
        elif r["kind"].endswith(".sub") or (r["kind"] == "overwrite.reverted" and r["intended"]):
            typed, intended = r["typed"], r["intended"]
            labels = r["typed_label"], r["intended_label"]
        else:
            continue
        entry = merged[(typed, intended)]
        entry["typed_label"], entry["intended_label"] = labels
        entry["count"] += r["count"]
        if r["kind"] == "overwrite.kept":
            entry["fixed"] += r["count"]
        elif r["kind"] == "overwrite.reverted":
            entry["back"] += r["count"]
    return merged


def report(layout, rows, top, min_count, out):
    syllables = total(rows, "syllable")
    print(f"== {layout}: {syllables} syllables ==", file=out)

    parts = []
    for stage in ("reading", "composed"):
        counts = [(outcome, total(rows, f"{stage}.{outcome}"))
                  for outcome in ("sub", "extra", "missing", "rewrite", "restart")]
        shown = " ".join(f"{outcome} {per_mille(count, syllables)}" for outcome, count in counts if count)
        if shown:
            parts.append(f"{stage} {shown}")
    fixed = total(rows, "overwrite.kept")
    if fixed:
        parts.append(f"fixed in place {per_mille(fixed, syllables)}")
    back = total(rows, "overwrite.reverted")
    if back:
        parts.append(f"pressed back {per_mille(back, syllables)}")
    late = sum(r["count"] for r in rows if r["kind"] in LATE_OVERWRITES)
    if late:
        parts.append(f"late overwrite {per_mille(late, syllables)}")
    print(f"repairs per 1000 syllables: {' | '.join(parts) or 'none'}", file=out)

    key_counts = {r["typed"]: r["count"] for r in rows if r["kind"] == "key"}
    merged = slips_of(rows)
    slips = sum(entry["count"] for entry in merged.values())
    near = sum(e["count"] for (a, b), e in merged.items() if adjacent(a, b))
    finger = sum(e["count"] for (a, b), e in merged.items() if same_finger(a, b))
    shown = [item for item in merged.items() if item[1]["count"] >= min_count]
    hidden = len(merged) - len(shown)
    print(f"slips {slips} (adjacent {near}, same finger {finger}); "
          f"{hidden} pair(s) under {min_count} hidden; P = slips / intended key typed", file=out)
    for (typed, intended), entry in sorted(shown, key=lambda item: (-item[1]["count"], item[0]))[:top]:
        base = key_counts.get(intended, 0)
        rate = f"{entry['count'] / base:.1%}" if base else "-"
        marks = [tag for tag, hit in (("adjacent", adjacent(typed, intended)),
                                      ("same finger", same_finger(typed, intended))) if hit]
        if entry["fixed"]:
            marks.append(f"fixed in place {entry['fixed']}")
        if entry["back"]:
            marks.append(f"pressed back {entry['back']}")
        print(f"  {key_name(entry['typed_label'], typed)} -> {key_name(entry['intended_label'], intended)}"
              f" {entry['count']} P={rate}{''.join('; ' + m for m in marks)}", file=out)

    # Neither is counted as a slip: a lone abandoned key matches any syllable,
    # and a late overwrite is more likely a dropped tone key.
    restarts, merges = defaultdict(int), defaultdict(int)
    for r in rows:
        if r["kind"] == "reading.restart":
            restarts[key_name(r["typed_label"], r["typed"])] += r["count"]
        elif r["kind"] in LATE_OVERWRITES:
            merges[f"{key_name(r['intended_label'], r['intended'])} -> "
                   f"{key_name(r['typed_label'], r['typed'])}"] += r["count"]
    for title, counts in (("one-key restarts", restarts), ("late overwrites", merges)):
        shown = sorted(counts.items(), key=lambda item: (-item[1], item[0]))[:top]
        print(f"{title} {sum(counts.values())}"
              f"{': ' + ', '.join(f'{name} {count}' for name, count in shown) if shown else ''}", file=out)

    # Two keys off is likelier a double slip than a different word; logs from
    # before rewrites kept their keys have no pairs to show.
    for stage in ("reading", "composed"):
        pairs = [r for r in rows if r["kind"] == f"{stage}.rewrite" and r["typed"]]
        if not pairs:
            continue
        near = sum(r["count"] for r in pairs if edit_distance(r["typed"], r["intended"]) == 2)
        shown = sorted(pairs, key=lambda r: (-r["count"], r["typed"], r["intended"]))[:top]
        print(f"{stage} rewrites {sum(r['count'] for r in pairs)} (two keys off {near}): " + ", ".join(
            f"{key_name(r['typed_label'], r['typed'])} -> {key_name(r['intended_label'], r['intended'])}"
            f" {r['count']}" for r in shown), file=out)

    no_candidate = sorted((r for r in rows if r["kind"] == "no_candidate"), key=lambda r: -r["count"])[:top]
    print("no candidate: " + (", ".join(f"{r['typed_label']} {r['count']}" for r in no_candidate) or "none"),
          file=out)

    picks = sorted((r for r in rows if r["kind"] == "candidate.pick"), key=lambda r: r["typed"])
    ranks = ", ".join(f"#{r['typed']} {r['count']}" for r in picks)
    count = total(rows, "candidate.pick")
    print(f"candidate picks {count} ({per_mille(count, syllables)}/1000)"
          f"{': ' + ranks if ranks else ''}", file=out)


def reading(qstring):
    syllables = []
    for i in range(0, len(qstring) - 1, 2):
        order = (ord(qstring[i + 1]) - 48) * 79 + (ord(qstring[i]) - 48)
        syllables.append((CONSONANTS[order % 22] + MIDDLE_VOWELS[(order // 22) % 4] +
                          VOWELS[(order // 88) % 14]).replace(" ", "") + TONES[(order // 1232) % 5])
    return "-".join(syllables)


# Learned picks of multi-syllable phrases the lexicon ranks below another
# phrase are the ones a lexicon weight change could fix for everyone. The count
# is per reading: corrections toward any candidate, the learned one included.
def lexicon_report(user_path, lexicon_path, min_picks, top, out):
    user, lexicon = connect(user_path), connect(lexicon_path)
    picks = dict(user.execute("SELECT qstring, selection_count FROM user_learning_stats "
                              "WHERE store = 'override'"))
    learned = user.execute("SELECT qstring, current FROM user_candidate_override_cache").fetchall()
    missing, weak = [], []
    for qstring, current in learned:
        candidates = lexicon.execute("SELECT current, max(probability) AS p FROM unigrams "
                                     "WHERE qstring = ? GROUP BY current ORDER BY p DESC",
                                     (qstring,)).fetchall()
        weights = dict(candidates)
        count = picks.get(qstring, 0)
        if current not in weights:
            missing.append((count, qstring, current))
        elif len(qstring) > 2 and candidates[0][0] != current and count >= min_picks:
            weak.append((count, qstring, current, candidates[0], weights[current]))
    user.close()
    lexicon.close()

    print(f"== lexicon: {len(learned)} learned picks, {len(missing)} not in lexicon, "
          f"{len(weak)} phrase(s) over a stronger one, reading corrected {min_picks}+ times ==", file=out)
    for count, qstring, current in sorted(missing, reverse=True)[:top]:
        print(f"  missing {reading(qstring)} {current} corrected {count}", file=out)
    for count, qstring, current, (best, best_p), p in sorted(
            weak, key=lambda w: (-w[0], w[4] - w[3][1]))[:top]:
        print(f"  {reading(qstring)} {current} {p:.2f} < {best} {best_p:.2f} corrected {count}", file=out)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("db", nargs="?", type=Path, default=DEFAULT_DB)
    parser.add_argument("--top", type=int, default=10)
    parser.add_argument("--min-count", type=int, default=2, help="hide slip pairs seen fewer times")
    parser.add_argument("--lexicon", action="store_true",
                        help="also check learned candidate picks against the lexicon")
    parser.add_argument("--user-db", type=Path, default=DEFAULT_USER_DB)
    parser.add_argument("--lexicon-db", type=Path, default=DEFAULT_LEXICON)
    parser.add_argument("--min-picks", type=int, default=3)
    parser.add_argument("--baseline", type=Path,
                        help="a copy of the log; report only what was added since")
    args = parser.parse_args(argv)
    if not args.db.exists():
        # The loader parses the plist file itself, so edit it in place rather
        # than through cfprefsd.
        print(f"{args.db} not found. Enable it with:\n"
              "  plutil -replace TypingRepairLog -string true "
              "~/Library/Preferences/com.chiakey.ChiaKey.SmartMandarin.plist",
              file=sys.stderr)
        return 1
    if args.baseline and not args.baseline.exists():
        print(f"{args.baseline} not found.", file=sys.stderr)
        return 1
    layouts = load(args.db, args.baseline)
    if not layouts:
        print("No typing repairs recorded yet.")
    for layout in sorted(layouts):
        report(layout, layouts[layout], args.top, args.min_count, sys.stdout)
    if args.lexicon:
        lexicon_report(args.user_db, args.lexicon_db, args.min_picks, args.top, sys.stdout)
    return 0


if __name__ == "__main__":
    sys.exit(main())
