#!/usr/bin/env python3
"""Exercise platform filtering against a temporary Git history."""
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


class ReleaseChangelogTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.repo = Path(self.temp.name)
        self.git("init", "-q")
        self.git("config", "user.name", "Test")
        self.git("config", "user.email", "test@example.invalid")
        self.commit("fix(mac): initial version", "mac.m")
        self.git("tag", "v1.2.6")

    def git(self, *args):
        return subprocess.check_output(["git", *args], cwd=self.repo, text=True).strip()

    def commit(self, subject, *paths):
        for name in paths:
            path = self.repo / name
            path.parent.mkdir(parents=True, exist_ok=True)
            with path.open("a") as out:
                out.write(subject + "\n")
        self.git("add", ".")
        self.git("commit", "-qm", subject)

    def notes(self, *args):
        return subprocess.check_output(
            [sys.executable, str(ROOT / "Scripts/generate-release-notes.py"), "--platform", "macos", *args],
            cwd=self.repo, text=True,
        )

    def test_platforms_and_internal_commits(self):
        self.commit('feat(win): Windows update', 'shared.cpp')
        self.commit('fix(mac): Mac focus', 'shared.cpp')
        self.commit('fix: Shared fix', 'shared.cpp')
        self.commit('ci: build both', '.github/workflows/test.yml')
        self.commit('docs: explain updates', 'Docs/updates.md')
        self.commit('refactor: internals', 'shared.cpp')
        self.commit('feat: legacy Windows settings', 'shared.cpp')
        self.commit('fix: legacy composition focus', 'ChiaKey-Source/Loaders/Windows-TSF/TextService.cpp')
        self.commit('fix: legacy Mac symbols', 'ChiaKey-Source/Loaders/OSX-IMK/InputController.mm')
        notes = self.notes('--since', 'v1.2.6')
        self.assertIn('Mac focus', notes)
        self.assertIn('Shared fix', notes)
        self.assertIn('legacy Mac symbols', notes)
        for omitted in ['Windows update', 'legacy Windows settings', 'legacy composition focus',
                        'build both', 'explain updates', 'internals']:
            self.assertNotIn(omitted, notes)
        windows = subprocess.check_output(
            [sys.executable, str(ROOT / 'Scripts/generate-release-notes.py'), '--platform', 'windows', '--since', 'v1.2.6'],
            cwd=self.repo, text=True)
        self.assertIn('Windows update', windows)
        self.assertIn('Shared fix', windows)
        self.assertIn('legacy composition focus', windows)
        self.assertNotIn('Mac focus', windows)
        self.assertNotIn('legacy Mac symbols', windows)

    def test_shared_paths_override_keywords_and_ios_only_is_excluded(self):
        self.commit('fix: Windows and macOS shared input', 'ChiaKey-Source/Frameworks/ChiaKeyCore/Source/ChiaKeyCore.cpp')
        self.commit('feat: iOS keyboard', 'ChiaKey-Source/Loaders/iOS/Keyboard.swift')
        self.commit('feat: Windows iOS bridge', 'ChiaKey-Source/Loaders/iOS/Bridge.swift')
        self.commit('fix: Unknown path fallback', 'unknown.txt')
        for platform in ['macos', 'windows']:
            notes = subprocess.check_output(
                [sys.executable, str(ROOT / 'Scripts/generate-release-notes.py'), '--platform', platform, '--since', 'v1.2.6'],
                cwd=self.repo, text=True)
            self.assertIn('Windows and macOS shared input', notes)
            self.assertIn('Unknown path fallback', notes)
            self.assertNotIn('iOS keyboard', notes)
            self.assertNotIn('iOS bridge', notes)

    def test_stable_notes_include_beta_series_and_no_repeat_after_release(self):
        self.commit('feat: Feature in beta', 'shared.cpp')
        self.git('tag', 'v1.2.7-beta.1')
        self.commit('fix: Later fix', 'shared.cpp')
        self.assertIn('Feature in beta', self.notes('--since', 'v1.2.6'))
        self.assertNotIn('Feature in beta', self.notes('--since', 'v1.2.7-beta.1'))
        self.assertIn('Later fix', self.notes('--since', 'v1.2.7-beta.1'))
        self.git('tag', 'v1.2.7')
        self.assertEqual(self.notes('--since', 'v1.2.7'), '')
        self.assertIn('Feature in beta', self.notes())

    def merge(self, number, title, *paths):
        self.git("checkout", "-qb", f"pr{number}")
        self.commit("fix: step inside the pull request", *paths)
        self.git("checkout", "-q", "-")
        self.git("merge", "-q", "--no-ff", "-m", f"Merge pull request #{number} from someone/branch", "-m", title, f"pr{number}")

    def pull_notes(self, platform, output, pulls):
        path = self.repo.parent / (self.repo.name + "-pulls.json")
        self.addCleanup(path.unlink, missing_ok=True)
        path.write_text(json.dumps([{"title": "", "html_url": f"https://example.invalid/{p['number']}",
                                     "author_association": "OWNER", **p} for p in pulls]), encoding="utf-8")
        return subprocess.check_output(
            [sys.executable, str(ROOT / "Scripts/generate-release-notes.py"), "--platform", platform,
             "--since", "v1.2.6", "--pulls", str(path), "--output", output], cwd=self.repo, encoding="utf-8")

    def test_notes_come_from_the_pull_request_section(self):
        self.merge(1, "chore: pin the lexicon", "shared.cpp")
        self.merge(2, "feat: log sentences in dev builds", "shared.cpp")
        self.merge(3, "fix(win): tofu", "shared.cpp")
        self.commit("fix: pushed without a pull request", "shared.cpp")
        pulls = [
            {"number": 1, "body": "## 更新說明\r\n- 全平台：選字更準確\r\n- macOS: 更省電\r\n\r\n## Summary\r\n- Windows：not a note"},
            {"number": 2, "body": "## 更新說明\n無\n\n## Summary\nx"},
            {"number": 3, "body": "Arial has no Han glyphs.\n<!-- This is an auto-generated comment: x -->\n## Summary by bot\nbot text"},
        ]
        mac = self.pull_notes("macos", "written", pulls)
        self.assertEqual(mac, "- 選字更準確\n- 更省電\n")
        windows = self.pull_notes("windows", "written", pulls)
        self.assertIn("- 選字更準確\n", windows)
        self.assertIn("- fix(win): tofu ([#3]", self.pull_notes("windows", "unwritten", pulls))
        self.assertEqual(self.pull_notes("windows", "written", pulls[1:]), "")
        for omitted in ["更省電", "tofu", "not a note", "bot text", "log sentences", "step inside"]:
            self.assertNotIn(omitted, windows)
        self.assertIn("<notes>\n- 選字更準確\n- 更省電\n</notes>", self.pull_notes("macos", "prompt", pulls))
        self.assertIn("<notes>\n- 選字更準確\n</notes>", self.pull_notes("windows", "prompt", pulls))
        self.assertEqual(self.pull_notes("macos", "prompt", pulls[1:]), "")
        full = self.pull_notes("windows", "full", pulls)
        self.assertIn("- chore: pin the lexicon ([#1](https://example.invalid/1))", full)
        self.assertIn("log sentences in dev builds", full)
        self.assertNotIn("tofu", self.pull_notes("macos", "full", pulls))
        self.assertNotIn("log sentences", self.pull_notes("windows", "unwritten", pulls))

    def test_pull_requests_merged_into_a_merged_branch_are_found_once(self):
        self.git("checkout", "-qb", "long-branch")
        self.commit("fix: step on the long branch", "shared.cpp")
        self.merge(5, "feat: inner", "inner.cpp")
        self.commit("fix: last step on the long branch", "shared.cpp")
        self.git("checkout", "-q", "-B", "trunk", "v1.2.6")
        self.commit("fix: direct push", "other.cpp")
        self.git("merge", "-q", "--no-ff", "-m", "Merge pull request #6 from someone/long-branch", "-m", "feat: outer", "long-branch")
        pulls = [{"number": 5, "body": "## 更新說明\n- 全平台：內層"}, {"number": 6, "body": "## 更新說明\n- 全平台：外層"}]
        self.assertEqual(sorted(self.pull_notes("macos", "written", pulls).splitlines()), ["- 內層", "- 外層"])
        full = self.pull_notes("macos", "full", pulls)
        self.assertEqual(len(full.splitlines()), 3)
        self.assertIn("direct push", full)
        self.assertNotIn("step", full)

    def test_outside_author_description_is_not_published(self):
        self.merge(4, "fix: title at merge time", "shared.cpp")
        pulls = [{"number": 4, "title": "edited later", "body": "## 更新說明\n- 全平台：edited later",
                  "author_association": "CONTRIBUTOR"}]
        self.assertEqual(self.pull_notes("macos", "written", pulls), "")
        for output in ["full", "unwritten"]:
            notes = self.pull_notes("macos", output, pulls)
            self.assertIn("title at merge time", notes)
            self.assertNotIn("edited later", notes)

    def test_description_check(self):
        template = (ROOT / ".github/pull_request_template.md").read_text(encoding="utf-8")
        cases = {
            "## 更新說明\n- 全平台：改善\n": True, "## 更新說明\n無\n## Summary": True, "## 更新說明\n- 無": True,
            "## Summary\nx": False, "": False, template: False, "## 更新說明\n- Linux：改善": False,
            "## 更新說明\n改善選字": False, "## 更新說明\n- macOS：": False, "## 更新說明\n- macOS：`<details>` 標籤": False, "## 更新說明\n無\n- macOS：改善": False,
        }
        for body, valid in cases.items():
            with self.subTest(body=body):
                path = self.repo / "body.md"
                path.write_text(body, encoding="utf-8")
                result = subprocess.run([sys.executable, str(ROOT / "Scripts/generate-release-notes.py"),
                                         "--check", str(path)], capture_output=True)
                self.assertEqual(result.returncode == 0, valid)

    def test_workflow_ignores_higher_windows_and_unmerged_mac_tags(self):
        self.git("tag", "win-v99.0.0-beta.1")
        original = self.git("rev-parse", "HEAD")
        self.git("checkout", "-qb", "future")
        self.commit("fix(mac): future work", "mac.m")
        self.git("tag", "v99.0.0")
        self.git("checkout", "-q", original)
        workflow = (ROOT / ".github/workflows/release.yml").read_text(encoding="utf-8")
        selection = next(line.strip() for line in workflow.splitlines() if line.strip().startswith('latest="'))
        latest = subprocess.check_output(
            ["bash", "-c", selection + '\n printf "%s" "$latest"'],
            cwd=self.repo, text=True,
        )
        self.assertEqual(latest, "v1.2.6")


if __name__ == "__main__":
    unittest.main()
