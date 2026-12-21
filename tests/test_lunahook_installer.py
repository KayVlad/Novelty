import contextlib
import copy
import fcntl
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import select
import signal
import tarfile
import tempfile
import unittest
from unittest.mock import patch
import zipfile

SCRIPT = Path(__file__).resolve().parents[1] / 'scripts/install-lunahook.py'
spec = importlib.util.spec_from_file_location('lunahook', SCRIPT)
luna = importlib.util.module_from_spec(spec)
spec.loader.exec_module(luna)


def pin(data):
    return dict(size=len(data), sha256=hashlib.sha256(data).hexdigest())


class LunaHookTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.data = Path(self.temp.name) / 'portable/data'
        self.payloads = {}
        self.catalog = dict(schema=1, recommended='1.0', releases={})
        self.requests = []
        for version in ('1.0', '2.0', '3.0'):
            url = f'https://github.com/HIllya51/LunaTranslator/releases/download/v{version}/LunaTranslator_x64_win7.zip'
            files = {}
            archive = io.BytesIO()
            with zipfile.ZipFile(archive, 'w') as z:
                for name in ('LunaHost64.dll', 'LunaHook32.dll', 'LunaHook64.dll', 'LICENSE'):
                    data = (version + name).encode()
                    files[name] = dict(member='upstream/' + name, **pin(data))
                    z.writestr('upstream/' + name, data)
                z.writestr('../../unlisted', 'ignored')
            payload = archive.getvalue()
            self.payloads[url] = payload
            self.catalog['releases'][version] = dict(url=url, files=files, **pin(payload))
        self.enterContext(contextlib.redirect_stderr(io.StringIO()))

    def store(self, target='1.0', offline=False):
        def download(url):
            self.assertFalse(offline, 'A verified offline operation went to the network')
            self.requests.append(url)
            return io.BytesIO(self.payloads[url])
        return luna.ToolStore(self.data, dict(self.catalog, recommended=target), download)

    def test_absent_until_explicitly_installed(self):
        store = self.store(offline=True)
        for action in ('status', 'update', 'remove'):
            self.assertEqual(store.run(action)['status'], 'absent')
        self.assertFalse(self.data.exists())
        path = Path(self.store().run('install')['path'])
        self.assertEqual(self.store(offline=True).run('status')['path'], str(path))
        self.assertEqual(self.store(offline=True).run('install')['path'], str(path))
        self.assertEqual(self.store(offline=True).run('update')['path'], str(path))
        self.assertFalse(any(self.data.rglob('unlisted')))
        self.assertEqual(len(self.requests), 1)

    def test_damaged_archive_member_or_size_preserves_active(self):
        old = self.store().run('install')['path']
        for where, field in [('archive', 'sha256'), ('archive', 'size'), ('member', 'sha256'), ('member', 'size')]:
            with self.subTest(where=where, field=field):
                catalog = copy.deepcopy(self.catalog)
                release = catalog['releases']['2.0']
                target = release if where == 'archive' else release['files']['LunaHook32.dll']
                target[field] = '0' * 64 if field == 'sha256' else target['size'] + 1
                store = luna.ToolStore(self.data, dict(catalog, recommended='2.0'), self.store().download)
                with self.assertRaises(ValueError):
                    store.run('update')
                self.assertEqual(self.store(offline=True).run('status')['path'], old)
                self.assertEqual(list(store.versions.iterdir()), [Path(old)])

    def test_secondary_provider_package_is_verified_before_activation(self):
        old = self.store().run('install')['path']
        url = 'https://github.com/hamstu/kimochi/releases/download/v1.2.0/Kimochi_1.2.0_amd64.deb'
        member = 'usr/lib/Kimochi/hookd/kimochi-hookd-x64.exe'
        helper = b'fixture text helper'
        tar_bytes = io.BytesIO()
        with tarfile.open(fileobj=tar_bytes, mode='w:gz') as package:
            info = tarfile.TarInfo(member)
            info.size = len(helper)
            package.addfile(info, io.BytesIO(helper))
        payload = tar_bytes.getvalue()
        header = f'{"data.tar.gz/":16}{0:12}{0:6}{0:6}{"100644":8}{len(payload):10}`\n'.encode()
        archive = b'!<arch>\n' + header + payload
        release = self.catalog['releases']['2.0']
        release['provider'] = dict(url=url, **pin(archive))
        release['files']['helper.exe'] = dict(deb=member, **pin(helper))
        self.payloads[url] = archive[:-1]
        with self.assertRaisesRegex(ValueError, 'verification'):
            self.store('2.0').run('update')
        self.assertEqual(self.store(offline=True).run('status')['path'], old)
        self.payloads[url] = archive
        release['files']['helper.exe']['sha256'] = '0' * 64
        with self.assertRaisesRegex(ValueError, 'verification'):
            self.store('2.0').run('update')
        self.assertEqual(self.store(offline=True).run('status')['path'], old)
        release['files']['helper.exe'].update(pin(helper))
        new = Path(self.store('2.0').run('update')['path'])
        self.assertEqual((new / 'helper.exe').read_bytes(), helper)
        self.assertEqual(self.store('2.0', offline=True).run('rollback')['path'], old)

    def test_process_cancel_during_download_and_retry(self):
        # Synchronize at the first read, while the writer owns its lock and staging directory.
        store = self.store()
        reader, writer = os.pipe()
        class Paused(io.BytesIO):
            def read(self, count):
                os.write(writer, b'1')
                signal.pause()
        pid = os.fork()
        if pid == 0:
            os.close(reader)
            try:
                store.download = lambda url: Paused()
                store.run('install')
            finally:
                os._exit(99)
        os.close(writer)
        try:
            self.assertTrue(select.select([reader], [], [], 3)[0])
            self.assertEqual(os.read(reader, 1), b'1')
            self.assertEqual(self.store(offline=True).run('status')['status'], 'absent')
            with self.assertRaisesRegex(ValueError, 'Another Novelty'):
                self.store().run('install')
        finally:
            os.close(reader)
            os.kill(pid, signal.SIGTERM)
            _, status = os.waitpid(pid, 0)
        self.assertEqual(os.waitstatus_to_exitcode(status), -signal.SIGTERM)
        self.assertFalse(store.pointer.exists())
        path = Path(store.run('install')['path'])
        self.assertEqual(list(store.versions.iterdir()), [path])
        self.assertEqual(list(self.data.iterdir()), [self.data / 'tools'])

    def test_lease_allows_staging_and_defers_activation_and_removal(self):
        v1 = Path(self.store().run('install')['path'])
        store = self.store('2.0')
        with luna.locked(store.session_lock, fcntl.LOCK_SH):
            self.assertEqual(store.run('update')['status'], 'staged')
            self.assertEqual(store.run('status')['path'], str(v1))
            self.assertEqual(self.store('2.0', offline=True).run('update')['status'], 'staged')
            with self.assertRaisesRegex(ValueError, 'active hook session'):
                store.run('remove')
        v2 = Path(self.store('2.0', offline=True).run('update')['path'])
        self.assertTrue(v1.is_dir())
        with luna.locked(store.session_lock, fcntl.LOCK_SH):
            with self.assertRaisesRegex(ValueError, 'active hook session'):
                store.run('rollback')
        offline = self.store('2.0', offline=True)
        self.assertEqual(offline.run('rollback')['path'], str(v1))
        self.assertEqual(offline.run('update')['status'], 'held')
        self.assertEqual(offline.run('install')['path'], str(v2))

    def test_interruption_at_pointer_publication(self):
        v1 = Path(self.store().run('install')['path'])
        store = self.store('2.0')
        write = luna.write_json
        for after_staging in (False, True):
            def interrupt(path, value):
                if path == store.pointer and (not after_staging or value['active'] != v1.name):
                    raise InterruptedError('fixture interruption')
                write(path, value)

            with patch.object(luna, 'write_json', interrupt), self.assertRaises(InterruptedError):
                store.run('update')
            self.assertEqual(self.store(offline=True).run('status')['path'], str(v1))
            self.assertEqual(bool(store.state()['staged']), after_staging)
        self.assertEqual(self.store('2.0', offline=True).run('update')['status'], 'ready')
        self.assertEqual(len(list(store.versions.iterdir())), 2)

    def test_new_catalog_after_rollback_and_independent_removal(self):
        unrelated = self.data / 'tools/other/data'
        unrelated.parent.mkdir(parents=True)
        unrelated.write_text('keep')
        v1 = Path(self.store().run('install')['path'])
        v2 = Path(self.store('2.0').run('update')['path'])
        self.store('2.0').run('rollback')
        v3 = Path(self.store('3.0').run('update')['path'])
        self.assertTrue(v1.is_dir())
        self.assertFalse(v2.exists())
        self.assertTrue(v3.is_dir())
        self.assertEqual(self.store().run('remove')['status'], 'removed')
        self.assertFalse(self.store().root.exists())
        self.assertEqual(unrelated.read_text(), 'keep')
        self.assertEqual(self.store().run('remove')['status'], 'absent')

    def test_corrupt_active_is_repaired_without_losing_previous(self):
        v1 = Path(self.store().run('install')['path'])
        store = self.store('2.0')
        old = Path(store.run('update')['path'])
        path = old / 'LunaHost64.dll'
        path.write_bytes(b'!' * path.stat().st_size)
        with self.assertRaisesRegex(ValueError, 'SHA-256'):
            store.run('status')
        with luna.locked(store.session_lock, fcntl.LOCK_SH):
            self.assertEqual(store.run('install')['status'], 'staged')
            self.assertTrue(old.exists())
        new = Path(store.run('update')['path'])
        self.assertNotEqual(new, old)
        self.assertFalse(old.exists())
        self.assertTrue(v1.exists())
        self.assertEqual(store.run('rollback')['path'], str(v1))

    def test_reject_missing_extra_linked_files_and_untrusted_receipt(self):
        for fault in ('missing', 'extra', 'symlink', 'receipt'):
            store = self.store()
            path = Path(store.run('install')['path'])
            if fault == 'missing':
                (path / 'LunaHook32.dll').unlink()
            elif fault == 'extra':
                (path / 'msvcrt.dll').touch()
            elif fault == 'symlink':
                (path / 'LunaHost64.dll').unlink()
                (path / 'LunaHost64.dll').symlink_to(path / 'LunaHook64.dll')
            else:
                (path / 'manifest.json').write_text('{}')
            with self.subTest(fault=fault), self.assertRaises(ValueError):
                store.run('status')
            store.run('remove')

    def test_damaged_pointer_and_managed_directory_link(self):
        store = self.store()
        store.run('install')
        store.pointer.write_text(json.dumps(dict(luna.EMPTY, active='../escape')))
        with self.assertRaisesRegex(ValueError, 'version directory'):
            store.run('status')
        store.run('remove')
        other = self.data / 'other'
        other.mkdir()
        store.root.symlink_to(other, target_is_directory=True)
        for action in ('status', 'install', 'remove'):
            with self.assertRaisesRegex(ValueError, 'symbolic link'):
                store.run(action)
        self.assertEqual(list(other.iterdir()), [])

    def test_bundled_release_has_host_both_architectures_and_genuine_notices(self):
        catalog = luna.read_json(luna.BUNDLE / 'catalog.json')
        store = luna.ToolStore(self.data, catalog)
        release = store.releases[store.target]
        direct = luna.ToolStore(self.data, catalog, direct=True)
        self.assertNotEqual(direct.root, store.root)
        self.assertEqual(direct.session_lock, store.session_lock)
        standalone = direct.releases[direct.target]
        self.assertNotIn('provider', standalone)
        for arch in ('32', '64'):
            self.assertIn(f'LunaSubprocess{arch}.exe', standalone['files'])
            hook = f'LunaHook{arch}.dll'
            self.assertEqual(standalone['files'][hook], release['files'][hook])
        self.assertEqual(standalone['files']['LunaHost64.dll'], release['files']['LunaHost64.dll'])
        for name in ('LunaHost64.dll', 'kimochi-hookd-x64.exe', 'kimochi-hookd-x86.exe', 'LunaHook64.dll',
                     'LunaHook32.dll', 'LICENSE.LunaTranslator', 'COPYING.uchardet'):
            self.assertIn(name, release['files'])
        for name, item in release['files'].items():
            if 'notice' in item:
                data = (luna.BUNDLE / 'notices' / name).read_bytes()
                self.assertEqual(pin(data), {k: item[k] for k in ('size', 'sha256')})
                self.assertNotIn(b'<!doctype html', data.lower())
