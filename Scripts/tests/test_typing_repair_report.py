#!/usr/bin/env python3
"""Run the typing repair report against a hand-built log."""
import sqlite3
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "Scripts/typing-repair-report.py"

ROWS = [
    ("Standard", "syllable", "", "", "", "", 200),
    ("Standard", "key", "4", "", "ˋ", "", 50),
    ("Standard", "reading.sub", "5", "4", "ㄓ", "ˋ", 5),
    ("Standard", "composed.sub", "5", "4", "ㄓ", "ˋ", 5),
    ("Standard", "overwrite.repaired", "5", "g", "ㄓ", "ㄕ", 9),
    ("Standard", "overwrite.kept", "5", "g", "ㄓ", "ㄕ", 1),
    ("Standard", "overwrite.kept", "4", "5", "ˋ", "ㄓ", 2),
    ("Standard", "overwrite.reverted", "5", "4", "ㄓ", "ˋ", 3),
    ("Standard", "overwrite.reverted", "g", "", "ㄕ", "", 1),
    ("Standard", "reading.restart", "f", "j", "ㄑ", "ㄨ", 4),
    ("Standard", "reading.restart", "f", "u", "ㄑ", "ㄧ", 2),
    ("Standard", "overwrite.kept.late", "g", "1", "ㄕ", "ㄅ", 3),
    ("Standard", "overwrite.repaired.late", "g", "1", "ㄕ", "ㄅ", 1),
    ("Standard", "composed.rewrite", "", "", "", "", 1),
    ("Standard", "composed.rewrite", "ak7", "yp3", "ㄇㄜ˙", "ㄗㄣˇ", 2),
    ("Standard", "composed.rewrite", "gj4", "1u4", "ㄕㄨˋ", "ㄅㄧˋ", 1),
    ("Standard", "no_candidate", "x", "", "ㄌ", "", 2),
    ("Standard", "candidate.pick", "0", "", "", "", 4),
]


class TypingRepairReportTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.db = Path(self.temp.name) / "TypingRepairLog.db"
        db = sqlite3.connect(self.db)
        db.execute("CREATE TABLE typing_repair_stats (layout, kind, typed, intended, "
                   "typed_label, intended_label, count, last_seen)")
        db.executemany("INSERT INTO typing_repair_stats VALUES (?, ?, ?, ?, ?, ?, ?, 0)", ROWS)
        db.commit()
        db.close()

    def run_report(self, *args):
        return subprocess.run([sys.executable, str(SCRIPT), *args],
                              capture_output=True, text=True)

    def test_merges_stages_and_rates_against_intended_key(self):
        result = self.run_report(str(self.db))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("== Standard: 200 syllables ==", result.stdout)
        self.assertIn("reading sub 25.0 restart 30.0 | composed sub 25.0 rewrite 20.0 | fixed in place 15.0 | "
                      "pressed back 20.0 | late overwrite 20.0", result.stdout)
        self.assertIn("composed rewrites 3 (two keys off 1): ㄇㄜ˙(ak7) -> ㄗㄣˇ(yp3) 2, "
                      "ㄕㄨˋ(gj4) -> ㄅㄧˋ(1u4) 1", result.stdout)
        self.assertNotIn("reading rewrites", result.stdout)
        self.assertIn("one-key restarts 6: ㄑ(f) 6", result.stdout)
        self.assertIn("late overwrites 4: ㄅ(1) -> ㄕ(g) 4", result.stdout)
        self.assertNotIn("ㄑ(f) -> ㄨ(j)", result.stdout)
        self.assertIn("slips 16 (adjacent 15, same finger 16); 1 pair(s) under 2 hidden", result.stdout)
        self.assertIn("ㄓ(5) -> ˋ(4) 15 P=30.0%; adjacent; same finger; fixed in place 2; pressed back 3", result.stdout)
        self.assertNotIn("ㄕ(g) -> ㄓ(5)", result.stdout)
        self.assertIn("no candidate: ㄌ 2", result.stdout)
        self.assertIn("candidate picks 4 (20.0/1000): #0 4", result.stdout)
        self.assertNotIn("== lexicon", result.stdout)

    def test_lexicon_lists_weak_and_missing_phrases(self):
        user = Path(self.temp.name) / "user.db"
        lexicon = Path(self.temp.name) / "lexicon.db"
        db = sqlite3.connect(user)
        db.execute("CREATE TABLE user_learning_stats (store, qstring, selection_count, last_used)")
        db.execute("CREATE TABLE user_candidate_override_cache (qstring, current)")
        picks = [("abcd", "你做", 3), ("efgh", "罕見", 1), ("ij", "托", 4), ("klmn", "缺詞", 2)]
        db.executemany("INSERT INTO user_learning_stats VALUES ('override', ?, ?, 0)",
                       [(q, n) for q, _, n in picks])
        db.executemany("INSERT INTO user_candidate_override_cache VALUES (?, ?)",
                       [(q, w) for q, w, _ in picks])
        db.commit()
        db.close()
        db = sqlite3.connect(lexicon)
        db.execute("CREATE TABLE unigrams (qstring, current, probability, backoff)")
        db.executemany("INSERT INTO unigrams VALUES (?, ?, ?, 0)", [
            ("abcd", "你作", -1.25), ("abcd", "你做", -1.69),
            ("efgh", "罕件", -1.0), ("efgh", "罕見", -2.0),
            ("ij", "拖", -1.5), ("ij", "托", -1.6),
        ])
        db.commit()
        db.close()

        result = self.run_report(str(self.db), "--lexicon", "--user-db", str(user),
                                 "--lexicon-db", str(lexicon))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("4 learned picks, 1 not in lexicon, 1 phrase(s) over a stronger one, reading corrected 3+ times", result.stdout)
        self.assertIn("你做 -1.69 < 你作 -1.25 corrected 3", result.stdout)
        self.assertRegex(result.stdout, r"missing \S+ 缺詞 corrected 2")
        self.assertNotIn("罕見", result.stdout)
        self.assertNotIn("托", result.stdout)

    def test_baseline_reports_only_what_was_added_since(self):
        baseline = Path(self.temp.name) / "baseline.db"
        db = sqlite3.connect(baseline)
        db.execute("CREATE TABLE typing_repair_stats (layout, kind, typed, intended, "
                   "typed_label, intended_label, count, last_seen)")
        db.executemany("INSERT INTO typing_repair_stats VALUES (?, ?, ?, ?, ?, ?, ?, 0)", [
            ("Standard", "syllable", "", "", "", "", 100),
            ("Standard", "candidate.pick", "0", "", "", "", 4),
            ("Standard", "no_candidate", "x", "", "ㄌ", "", 1),
        ])
        db.commit()
        db.close()

        result = self.run_report(str(self.db), "--baseline", str(baseline))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("== Standard: 100 syllables ==", result.stdout)
        self.assertIn("no candidate: ㄌ 1", result.stdout)
        self.assertIn("candidate picks 0 (0.0/1000)\n", result.stdout)

    def test_missing_log_explains_how_to_enable(self):
        result = self.run_report(str(Path(self.temp.name) / "absent.db"))
        self.assertEqual(result.returncode, 1)
        self.assertIn("TypingRepairLog -string true", result.stderr)


if __name__ == "__main__":
    unittest.main()
