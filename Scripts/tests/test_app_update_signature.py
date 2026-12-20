#!/usr/bin/env python3
"""Release checksum signing: the shell tool CI runs, and the keys the Windows updater pins."""
import os
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / 'Scripts/release-checksums-signature.sh'
KEYS = ROOT / 'Scripts/app-update-keys'
SERVICE = ROOT / 'ChiaKey-Source/Loaders/Windows-TSF/Settings/UpdateService.cs'


def new_key(directory, key_id):
    pem = directory / f'{key_id}.pem'
    subprocess.run(['openssl', 'ecparam', '-name', 'prime256v1', '-genkey', '-noout', '-out', str(pem)], check=True)
    der = subprocess.run(['openssl', 'pkey', '-in', str(pem), '-pubout', '-outform', 'DER'],
                         check=True, capture_output=True).stdout
    return pem, der[-65:].hex()


class SigningToolTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.keys = self.root / 'keys'; self.keys.mkdir()
        self.release = self.root / 'release'; self.release.mkdir()
        (self.release / 'SHA256SUMS.txt').write_text('a' * 64 + '  ChiaKey-Windows-9.9.9-Setup.exe\n')
        self.pem, point = new_key(self.root, 'primary')
        (self.keys / 'primary.pub').write_text(point + '\n')

    def run_tool(self, mode, key=None):
        env = dict(os.environ, APP_UPDATE_KEYS_DIR=str(self.keys))
        env.pop('APP_UPDATE_SIGNING_KEY', None)
        if key is not None:
            env['APP_UPDATE_SIGNING_KEY'] = key.read_text()
        return subprocess.run(['bash', str(TOOL), mode, str(self.release)], env=env, capture_output=True, text=True)

    def test_sign_names_the_matching_key_and_verifies(self):
        result = self.run_tool('sign', self.pem)
        self.assertEqual(result.returncode, 0, result.stderr)
        line = (self.release / 'SHA256SUMS.txt.sig').read_text()
        self.assertRegex(line, r'\Aprimary [A-Za-z0-9+/]+={0,2}\n\Z')
        self.assertEqual(self.run_tool('verify').returncode, 0)

    def test_tampered_list_or_signature_fails(self):
        self.assertEqual(self.run_tool('sign', self.pem).returncode, 0)
        with (self.release / 'SHA256SUMS.txt').open('a') as list_file:
            list_file.write('b' * 64 + '  extra.exe\n')
        self.assertNotEqual(self.run_tool('verify').returncode, 0)
        (self.release / 'SHA256SUMS.txt.sig').write_text('primary  AAAA\n')
        self.assertNotEqual(self.run_tool('verify').returncode, 0)

    def test_unpinned_key_cannot_sign(self):
        stranger, _ = new_key(self.root, 'stranger')
        result = self.run_tool('sign', stranger)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('matches no key', result.stderr)
        self.assertFalse((self.release / 'SHA256SUMS.txt.sig').exists())

    def test_signature_by_a_removed_key_fails(self):
        self.assertEqual(self.run_tool('sign', self.pem).returncode, 0)
        (self.keys / 'primary.pub').unlink()
        self.assertNotEqual(self.run_tool('verify').returncode, 0)


class PinnedKeyTests(unittest.TestCase):
    def test_updater_pins_exactly_the_repository_keys(self):
        source = SERVICE.read_text(encoding='utf-8')
        block = re.search(r'ReleaseSigningKeys = new Dictionary<string, string>\s*\{(.*?)\};', source, re.S)
        self.assertIsNotNone(block)
        pinned = dict(re.findall(r'\{\s*"([A-Za-z0-9._-]+)",\s*"(04[0-9a-f]{128})"\s*\}', block.group(1)))
        files = {p.stem: p.read_text().strip() for p in KEYS.glob('*.pub')}
        self.assertEqual(pinned, files)
        self.assertGreaterEqual(len(files), 2, 'pin a release key and an offline backup key')


if __name__ == '__main__':
    unittest.main()
