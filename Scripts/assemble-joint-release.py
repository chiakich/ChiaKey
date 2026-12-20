#!/usr/bin/env python3
"""Assemble platform notes and checksums after both builds have succeeded."""
import argparse
import hashlib
import re
from pathlib import Path


def write_checksums(directory, tag):
    if not re.fullmatch(r"v\d+\.\d+\.\d+(?:-beta\.[1-9]\d*)?", tag):
        raise ValueError("invalid joint release tag")
    root = Path(directory)
    version = tag[1:]
    packages = list(root.glob("ChiaKey-*.pkg"))
    windows = root / f"ChiaKey-Windows-{version}-Setup.exe"
    if len(packages) != 1 or not windows.is_file():
        raise ValueError("a joint release requires exactly one macOS package and the matching Windows installer")
    expected_pkg = f"ChiaKey-{version}.pkg"
    # macOS packaging uses its numeric CFBundleVersion for beta filenames.
    if packages[0].name not in {expected_pkg, f"ChiaKey-{version.split('-')[0]}.pkg"}:
        raise ValueError("macOS package does not match the release version")
    checksums = "".join(f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n"
                        for p in sorted([packages[0], windows]))
    (root / "SHA256SUMS.txt").write_text(checksums, encoding="utf-8")


def assemble(directory, tag):
    write_checksums(directory, tag)
    root = Path(directory)
    version = tag[1:]
    sections = []
    if "-beta." in version:
        sections.append("> 此版本為 Beta 預覽版。\n")
    for platform, label in [("macos", "macOS"), ("windows", "Windows")]:
        full = (root / f"notes-{platform}.md").read_text(encoding="utf-8").strip()
        written = (root / f"written-{platform}.md").read_text(encoding="utf-8").strip()
        notes = written or ("- 這一版的變更請見 GitHub 發佈頁的「完整變更」。" if full else "- 此平台沒有額外的使用者可見變更。")
        # first, so the app's small update window opens on it
        summary_path = root / f"summary-{platform}.md"
        summary = summary_path.read_text(encoding="utf-8").strip() if summary_path.exists() else ""
        if summary:
            notes = summary + "\n\n" + notes
        if full:
            notes += f"\n\n<details>\n<summary>完整變更</summary>\n\n{full}\n\n</details>"
        extra_path = root / f"extra-{platform}.md"
        extra = extra_path.read_text(encoding="utf-8").strip() if extra_path.exists() else ""
        if extra:
            notes += "\n\n" + extra
        if platform == "windows":
            notes += "\n\nWindows 安裝檔尚未進行簽章。"
        (root / f"release-notes-{platform}.md").write_text(notes + "\n", encoding="utf-8")
        sections.append(f"## {label}\n\n{notes}\n")
    sections.append("macOS 請下載 `.pkg`；Windows 請下載 `ChiaKey-Windows-" + version + "-Setup.exe`。\n")
    (root / "RELEASE_NOTES.md").write_text("\n".join(sections), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--directory", required=True)
    parser.add_argument("--tag", required=True)
    # the signing job needs only the checksums, built the same way as the release's
    parser.add_argument("--checksums-only", action="store_true")
    args = parser.parse_args()
    (write_checksums if args.checksums_only else assemble)(args.directory, args.tag)
