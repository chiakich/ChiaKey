#!/usr/bin/env python3
"""Compare the settings apps' Smart Mandarin keys and defaults with the C++ header."""

import re
import unittest
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[2] / "ChiaKey-Source"
HEADER = SOURCE / "ModulePackages/OVIMMandarin/OVIMSmartMandarinSettings.h"
WINDOWS = SOURCE / "Loaders/Windows-TSF/Settings/SettingsForm.cs"
MAC = SOURCE / "PreferenceApplications/OSX/TakaoSmartPhonetic.m"

# Saved explicitly, so it also replaces the module's own keys for Hsu and ETen26.
MAC_DEFAULTS_THAT_DIFFER = {"CandidateSelectionKeys": "12345678"}

# SettingsForm.cs goes through helpers shared with the other input methods.
WINDOWS_HELPER_KEY = "UseCharactersSupportedByEncoding"

CPP_TYPES = {"char": "String", "bool": "Bool", "int": "Int"}


def read(path):
    text = path.read_text(encoding="utf-8")
    return re.sub(r"^\s*//.*$", "", text, flags=re.M)


def body(text, start):
    """The text from start up to the closing brace on start's own indentation."""
    begin = text.index(start)
    line = text.rfind("\n", 0, begin) + 1
    indent = re.match(r" *", text[line:]).group()
    return text[begin:text.index(f"\n{indent}}}", begin)]


def unquote(value):
    return value.strip('"')


def header_settings():
    """{key: (type, default)}"""
    text = read(HEADER)
    keys = dict(re.findall(r'^constexpr char k(\w+)Key\[\] = "(\w+)";$', text, re.M))
    defaults = {
        name: (CPP_TYPES[kind], unquote(value))
        for kind, name, value in re.findall(
            r"^constexpr (char|bool|int) k(\w+)Default(?:\[\])? = (.*);$", text, re.M)
    }
    declared = len(re.findall(r"^constexpr ", text, re.M))
    if keys.keys() != defaults.keys() or declared != len(keys) + len(defaults):
        raise AssertionError(f"{HEADER.name}: a key without a default, or a line not understood")
    return {key: defaults[name] for name, key in keys.items()}


class SmartMandarinSettings(unittest.TestCase):
    maxDiff = None

    def setUp(self):
        self.header = header_settings()

    def test_header_keys_are_the_names_in_users_files(self):
        # A rename would pass every other check once all copies were renamed too.
        self.assertEqual(self.header, {
            "KeyboardLayout": ("String", "Standard"),
            "CandidateSelectionKeys": ("String", ""),
            "CandidateCursorAtEndOfTargetBlock": ("Bool", "false"),
            "UseCharactersSupportedByEncoding": ("String", ""),
            "ShowCandidateListWithSpace": ("Bool", "true"),
            "ClearComposingTextWithEsc": ("Bool", "false"),
            "ComposingTextBufferSize": ("Int", "20"),
            "ShiftKeyAlwaysCommitUppercaseCharacters": ("Bool", "false"),
            "BacktickPunctuationPrefix": ("Bool", "false"),
            "ToneKeyReplacesPreviousTone": ("Bool", "true"),
            "PunctuationWidth": ("String", "Lexicon"),
            "LearningPaused": ("Bool", "false"),
        })

    def test_windows_settings_app(self):
        text = read(WINDOWS)
        loaded = {
            key: (kind, unquote(value))
            for kind, key, value in re.findall(
                r'\bsmartMandarin\.Get(\w+)\(\s*"(\w+)",\s*([^()]*?)\s*\)', text)
        }
        saved = {
            key: kind
            for kind, key in re.findall(r'\bsmartMandarin\.Set(\w+)\(\s*"(\w+)"', text)
        }

        self.assertIn("AllowsAllCharacters(smartMandarin)", text)
        self.assertIn("SetAllCharacters(smartMandarin,", text)
        kind, key, value = re.search(
            r'plist\.Get(\w+)\("(\w+)", ([^()]*)\)', body(text, "bool AllowsAllCharacters(")).groups()
        self.assertEqual(key, WINDOWS_HELPER_KEY)
        loaded[key] = (kind, unquote(value))
        kind, key = re.search(
            r'plist\.Set(\w+)\("(\w+)"', body(text, "void SetAllCharacters(")).groups()
        self.assertEqual(key, WINDOWS_HELPER_KEY)
        saved[key] = kind

        self.assertEqual(loaded, self.header)
        self.assertEqual(saved, {key: kind for key, (kind, _) in self.header.items()})

        fallback = re.search(r"if \(buffer <= 0\)\s*buffer = (\d+);", text).group(1)
        self.assertEqual(fallback, self.header["ComposingTextBufferSize"][1])

    def test_mac_preferences_app(self):
        text = read(MAC)
        shown = set(re.findall(r'valueForKey:@"(\w+)"', body(text, "- (void)setUI {")))
        defaults = {
            key: value
            for value, key in re.findall(
                r'setValue:@"([^"]*)"\s+forKey:@"(\w+)"', body(text, "- (void)awakeFromNib {"))
        }
        saved = set(re.findall(r'forKey:@"(\w+)"', body(text, "- (void)updateDictionary {")))

        expected = {key: value for key, (_, value) in self.header.items()}
        expected.update(MAC_DEFAULTS_THAT_DIFFER)
        self.assertEqual(defaults, expected)
        self.assertEqual(shown, set(self.header))
        self.assertEqual(saved, set(self.header))


if __name__ == "__main__":
    unittest.main()
