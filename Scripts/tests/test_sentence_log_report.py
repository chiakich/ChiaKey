#!/usr/bin/env python3
"""Run the sentence log report against a hand-built log."""
import json
import sqlite3
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "Scripts/sentence-log-report.py"


def words(*pairs):
    return json.dumps([{"r": r, "t": t} for r, t in pairs], ensure_ascii=False)


ROWS = [
    # right first time
    (1000, "old", words((["a1", "b1"], "你好")), None, "[]"),
    # one pick fixed one of two characters
    (2000, "old", words((["a1"], "在"), (["b2"], "換")), words((["a1"], "再"), (["b2"], "換")),
     json.dumps([{"kind": "candidate", "at": 0, "rank": 1, "t": "在"}], ensure_ascii=False)),
    # punctuation splits the gold rows; a completion is not a correction
    (3000, "new", words((["c1", "d1"], "測試"), (["_punctuation_,"], "，"), (["e1", "f1"], "一下")),
     words((["c1", "d1"], "測試"), (["_punctuation_,"], "，"), (["e1", "f1"], "一下")),
     json.dumps([{"kind": "completion", "at": 4, "rank": 0, "t": "一下"}])),
    # readings changed after the first pick, so the shown text cannot be compared
    (4000, "new", words((["g1"], "甲")), words((["h1"], "乙")),
     json.dumps([{"kind": "candidate", "at": 0, "rank": 2, "t": "乙"}], ensure_ascii=False)),
]


class SentenceLogReportTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.db = Path(self.temp.name) / "TypingSentenceLog.db"
        db = sqlite3.connect(self.db)
        db.execute("CREATE TABLE sentences (id INTEGER PRIMARY KEY, time, build, syllables, "
                   "pick_count, committed, shown, picks)")
        db.executemany("INSERT INTO sentences (time, build, committed, shown, picks) "
                       "VALUES (?, ?, ?, ?, ?)", ROWS)
        db.commit()
        db.close()

    def run_report(self, *args):
        return subprocess.run([sys.executable, str(SCRIPT), str(self.db), *args],
                              capture_output=True, text=True)

    def test_summarises_per_build(self):
        result = self.run_report()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertRegex(result.stdout, r"== old \(.*\) ==\nsentences 2, syllables 4, picks 1 "
                         r"\(250\.0/1000\), right first time 50\.0%, wrong before picks "
                         r"25\.00% of 4 \(0 sentence\(s\) edited")
        self.assertRegex(result.stdout, r"== new \(.*\) ==\nsentences 2, syllables 5, picks 1 "
                         r"\(200\.0/1000\), right first time 50\.0%, wrong before picks "
                         r"0\.00% of 4 \(1 sentence\(s\) edited")

    def test_build_filter(self):
        result = self.run_report("--build", "new")
        self.assertNotIn("== old", result.stdout)

    def test_gold_refuses_the_log_itself(self):
        alias = Path(self.temp.name) / "alias.db"
        os.link(self.db, alias)
        size = self.db.stat().st_size
        result = self.run_report("--gold", str(alias))
        self.assertEqual(result.returncode, 1)
        self.assertEqual(self.db.stat().st_size, size)

    def test_gold_export_splits_at_punctuation(self):
        out = Path(self.temp.name) / "gold.tsv"
        result = self.run_report("--gold", str(out))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(out.read_text().splitlines(), [
            "a1 b1\t你好\t0",
            "a1 b2\t在換\t0",
            "c1 d1\t測試\t0",
            "e1 f1\t一下\t0",
        ])


if __name__ == "__main__":
    unittest.main()
