#!/usr/bin/env python3
"""Run the real CDN pruning script against a local curl fixture."""
import json
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

CURL = '''#!/usr/bin/env python3
import os, sys
from pathlib import Path
args = sys.argv[1:]
root = Path(os.environ['PRUNE_FIXTURE_ROOT'])
path = args[-1].split('/fixture', 1)[1].lstrip('/')
if os.environ.get('PRUNE_FIXTURE_FAIL') == path:
    print('<Error/>')
    sys.exit(22 if '--fail' in args else 0)
if path.startswith('?'):
    prefix = path.split('prefix=')[1]
    keys = sorted(str(p.relative_to(root)) for p in root.rglob('*') if p.is_file())
    print('<ListBucketResult><IsTruncated>%s</IsTruncated>' % os.environ.get('PRUNE_FIXTURE_TRUNCATED', 'false')
          + '<Prefix>' + prefix + '</Prefix>'
          + ''.join('<Contents><Key>%s</Key></Contents>' % k for k in keys if k.startswith(prefix)))
elif args[args.index('-X') + 1] == 'DELETE': (root / path).unlink()
else: print((root / path).read_text())
'''


class PruneTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        tools = Path(temp.name) / 'bin'; tools.mkdir()
        (tools / 'curl').write_text(CURL); (tools / 'curl').chmod(0o755)
        self.root = Path(temp.name) / 'bucket'
        for tag in ['v1.2.9', 'v1.2.10', 'v2.0.0-beta.1', 'v2.0.0', 'v2.1.0-beta.9', 'v2.1.0-beta.10',
                    'v2.1.0-beta.11', 'v2.1.0']:
            version = tag[1:]
            self.put(f'releases/{tag}/ChiaKey-{version}.pkg')
            self.put(f'updates/windows/releases/{tag}/ChiaKey-Windows-{version}-Setup.exe')
            self.put(f'updates/windows/releases/{tag}/SHA256SUMS.txt')
            self.put(f'updates/windows/releases/{tag}/release-notes-windows.md')
            self.put(f'updates/macos/releases/{tag}/release-notes-macos.md')
        self.put('ChiaKey.pkg')
        self.put('lexicon-v2/f3/2026.12.1/lexicon.db')
        self.feeds('v2.1.0', 'v2.1.0')
        self.env = dict(os.environ, PATH=str(tools) + os.pathsep + os.environ['PATH'],
            PRUNE_FIXTURE_ROOT=str(self.root), R2_S3_ENDPOINT='https://example.invalid', R2_BUCKET='fixture',
            R2_ACCESS_KEY_ID='fixture', R2_SECRET_ACCESS_KEY='fixture', TAG='v2.1.0')

    def put(self, key, text='x'):
        path = self.root / 'chiakey' / key
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def feeds(self, stable, beta):
        for key in ['appcast.json', 'updates/macos/appcast.json', 'updates/windows/appcast.json']:
            self.put(key, json.dumps({'schema': 1, 'stable': {'tag': stable}, 'beta': {'tag': beta}}))

    def keys(self):
        return {str(p.relative_to(self.root / 'chiakey')) for p in self.root.rglob('*') if p.is_file()}

    def prune(self):
        return subprocess.run(['bash', str(ROOT / 'Scripts/prune-cdn-releases.sh')],
                              env=self.env, capture_output=True, text=True)

    def test_keeps_two_newest_per_channel_and_touches_only_installers(self):
        before = self.keys()
        result = self.prune()
        self.assertEqual(result.returncode, 0, result.stderr)
        gone = set()
        for tag in ['v1.2.9', 'v1.2.10', 'v2.0.0-beta.1', 'v2.1.0-beta.9']:
            gone |= {f'releases/{tag}/ChiaKey-{tag[1:]}.pkg',
                     f'updates/windows/releases/{tag}/ChiaKey-Windows-{tag[1:]}-Setup.exe'}
        self.assertEqual(before - self.keys(), gone)
        self.assertEqual(self.prune().stdout, '')

    def test_versions_named_by_a_feed_or_just_published_are_kept(self):
        self.feeds('v1.2.10', 'v2.0.0-beta.1')
        self.env['TAG'] = 'v1.2.9'
        self.assertEqual(self.prune().returncode, 0)
        for tag in ['v1.2.9', 'v1.2.10', 'v2.0.0-beta.1']:
            self.assertIn(f'releases/{tag}/ChiaKey-{tag[1:]}.pkg', self.keys())

    def test_each_feed_protects_its_own_versions(self):
        for key, tag in [('appcast.json', 'v1.2.9'), ('updates/macos/appcast.json', 'v1.2.10'),
                         ('updates/windows/appcast.json', 'v2.0.0-beta.1')]:
            self.put(key, json.dumps({'stable': {'tag': tag}}))
        self.assertEqual(self.prune().returncode, 0)
        for tag in ['v1.2.9', 'v1.2.10', 'v2.0.0-beta.1']:
            self.assertIn(f'releases/{tag}/ChiaKey-{tag[1:]}.pkg', self.keys())
        self.assertNotIn('releases/v2.1.0-beta.9/ChiaKey-2.1.0-beta.9.pkg', self.keys())

    def test_broken_tools_or_settings_delete_nothing(self):
        before = self.keys()
        grep = Path(self.env['PATH'].split(os.pathsep)[0]) / 'grep'
        grep.write_text('#!/bin/sh\nexit 2\n'); grep.chmod(0o755)
        self.assertNotEqual(self.prune().returncode, 0)
        grep.unlink()
        self.env['KEEP'] = '9' * 23
        self.assertNotEqual(self.prune().returncode, 0)
        self.assertEqual(self.keys(), before)

    def test_failed_delete_is_reported(self):
        self.env['PRUNE_FIXTURE_FAIL'] = 'chiakey/releases/v1.2.9/ChiaKey-1.2.9.pkg'
        self.assertNotEqual(self.prune().returncode, 0)
        self.assertIn('releases/v2.1.0/ChiaKey-2.1.0.pkg', self.keys())

    def test_any_failed_or_partial_read_deletes_nothing(self):
        before = self.keys()
        for name, value in [('PRUNE_FIXTURE_FAIL', 'chiakey/updates/windows/appcast.json'),
                            ('PRUNE_FIXTURE_FAIL', '?list-type=2&prefix=chiakey/updates/windows/releases/'),
                            ('PRUNE_FIXTURE_TRUNCATED', 'true')]:
            with self.subTest(value=value):
                self.env[name] = value
                self.assertNotEqual(self.prune().returncode, 0)
                self.assertEqual(self.keys(), before)
                del self.env[name]
        self.put('appcast.json', '{"schema":1}')
        self.assertNotEqual(self.prune().returncode, 0)
        self.assertEqual(self.keys(), before)


if __name__ == '__main__':
    unittest.main()
