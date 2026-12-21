#!/usr/bin/env python3
"""Manage Novelty's shared LunaHook release. No Wine process or game library is needed."""
import argparse
from contextlib import contextmanager
import errno
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import sys
import tarfile
import urllib.request
import uuid
import zipfile

BUNDLE = Path(__file__).resolve().parent / 'lunahook'
VERSION = r'[0-9]+(?:\.[0-9]+){1,3}(?:\+[0-9]+)?'
GENERATION = re.compile(VERSION + r'-[a-f0-9]{32}')
EMPTY = dict(schema=1, active=None, previous=None, staged=None, hold=None)
ACTIONS = ('status', 'install', 'update', 'rollback', 'remove')


def sync_dir(path):
    fd = os.open(path, os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def directory(path):
    if path.resolve() != path:
        raise ValueError(f'Managed directory contains a symbolic link: {path}')
    path.mkdir(parents=True, exist_ok=True, mode=0o700)


def read_json(path):
    if path.is_symlink() or not path.is_file() or path.stat().st_size > 512 * 1024:
        raise ValueError(f'Invalid managed file: {path}')
    return json.loads(path.read_bytes())


def write_json(path, value):
    temp = path.with_suffix('.new')
    temp.unlink(missing_ok=True)
    with temp.open('x') as stream:
        json.dump(value, stream, indent=2)
        stream.flush()
        os.fsync(stream.fileno())
    os.replace(temp, path)
    sync_dir(path.parent)


@contextmanager
def locked(path, mode):
    fd = os.open(path, os.O_CREAT | os.O_NOFOLLOW | os.O_RDWR, 0o600)
    try:
        fcntl.flock(fd, mode | fcntl.LOCK_NB)
        yield
    finally:
        os.close(fd)


def checked_stream(source, pin, label, destination=None, progress=False):
    digest = hashlib.sha256()
    size = 0
    last = -1
    while chunk := source.read(min(256 * 1024, pin['size'] - size + 1)):
        size += len(chunk)
        if size > pin['size']:
            raise ValueError(f'{label} exceeds its pinned size')
        digest.update(chunk)
        if destination is not None:
            destination.write(chunk)
        percent = size * 100 // max(1, pin['size'])
        if progress and percent != last:
            print(f'NOVELTY_PROGRESS {percent}', file=sys.stderr, flush=True)
            last = percent
    if size != pin['size'] or digest.hexdigest() != pin['sha256']:
        raise ValueError(f'{label} failed size or SHA-256 verification')


def fetch(url):
    req = urllib.request.Request(url, headers={'User-Agent': 'Novelty-LunaHook/1'})
    return urllib.request.urlopen(req, timeout=30)


def extract_provider(archive, stage, files):
    # The pinned Debian package is an ar archive containing a gzipped tar.
    wanted = {pin['deb']: (name, pin) for name, pin in files.items() if 'deb' in pin}
    with archive.open('rb') as stream:
        if stream.read(8) != b'!<arch>\n':
            raise ValueError('Invalid text helper package')
        while header := stream.read(60):
            if len(header) != 60 or header[-2:] != b'`\n':
                raise ValueError('Invalid text helper package header')
            size = int(header[48:58])
            if not 0 <= size <= archive.stat().st_size - stream.tell():
                raise ValueError('Invalid text helper package size')
            if header[:16].strip().rstrip(b'/') != b'data.tar.gz':
                stream.seek(size + size % 2, 1)
                continue
            with tarfile.open(fileobj=stream, mode='r|gz') as tar:
                for entry in tar:
                    if entry.name not in wanted:
                        continue
                    name, pin = wanted.pop(entry.name)
                    if not entry.isfile() or entry.size != pin['size']:
                        raise ValueError(f'Invalid text helper member: {name}')
                    with tar.extractfile(entry) as source, (stage / name).open('xb') as output:
                        checked_stream(source, pin, name, output)
                        output.flush()
                        os.fsync(output.fileno())
            break
    if wanted:
        raise ValueError('Missing files in the text helper package')


class ToolStore:
    def __init__(self, app_data, catalog, download=fetch, *, direct=False):
        self.root = Path(app_data).absolute() / 'tools' / ('lunahost' if direct else 'lunahook')
        self.versions = self.root / 'versions'
        self.pointer = self.root / 'active.json'
        self.session_lock = self.root.parent / '.lunahook-session.lock'
        self.writer_lock = self.root.parent / '.lunahook-install.lock'
        self.download = download
        self.releases = catalog['releases']
        # The direct adapter matches the callback ABI of this exact release.
        self.target = '12.1.4.1' if direct else catalog['recommended']
        if catalog['schema'] != 1 or self.target not in self.releases:
            raise ValueError('Invalid bundled LunaHook catalog')
        for version, release in self.releases.items():
            if not re.fullmatch(VERSION, version) or not release['files']:
                raise ValueError('Invalid bundled release')
            upstream = version.partition('+')[0]
            if release['url'] != f'https://github.com/HIllya51/LunaTranslator/releases/download/v{upstream}/LunaTranslator_x64_win7.zip':
                raise ValueError('Unexpected LunaHook archive URL')
            provider = release.get('provider', {})
            if provider and provider['url'] != 'https://github.com/hamstu/kimochi/releases/download/v1.2.0/Kimochi_1.2.0_amd64.deb':
                raise ValueError('Unexpected text helper archive URL')
            for name, pin in release['files'].items():
                if (not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_.-]*', name) or name == 'manifest.json'
                        or len(pin.keys() & {'notice', 'member', 'deb'}) != 1 or ('deb' in pin and not provider) or pin.get('notice', name) != name):
                    raise ValueError('Invalid bundled file mapping')
            for pin in [release, *([provider] if provider else []), *release['files'].values()]:
                if not 0 < pin['size'] <= 256 * 1024**2 or not re.fullmatch('[a-f0-9]{64}', pin['sha256']):
                    raise ValueError('Invalid bundled SHA-256 or size')

    def state(self):
        if self.root.resolve() != self.root or self.versions.resolve() != self.versions:
            raise ValueError('Managed LunaHook directory contains a symbolic link')
        if not self.pointer.exists() and not self.pointer.is_symlink():
            return EMPTY.copy()
        state = read_json(self.pointer)
        if set(state) != set(EMPTY) or state['schema'] != 1:
            raise ValueError('Unsupported LunaHook activation record')
        for field in ('active', 'previous', 'staged'):
            key = state[field]
            if key is not None and (not isinstance(key, str) or not GENERATION.fullmatch(key)):
                raise ValueError('Invalid LunaHook version directory in activation record')
        if state['hold'] is not None and (not isinstance(state['hold'], str) or not re.fullmatch(VERSION, state['hold'])):
            raise ValueError('Invalid LunaHook rollback hold')
        return state

    def verify(self, key):
        version = key.split('-')[0]
        release = self.releases.get(version)
        if not release:
            raise ValueError(f'LunaHook {version} is outside this Novelty compatibility catalog')
        folder = self.versions / key
        if folder.is_symlink() or not folder.is_dir():
            raise ValueError(f'Missing managed LunaHook directory for {version}')
        if set(p.name for p in folder.iterdir()) != {'manifest.json', *release['files']}:
            raise ValueError(f'Unexpected or missing files in LunaHook {version}')
        if read_json(folder / 'manifest.json') != release:
            raise ValueError(f'Manifest mismatch for LunaHook {version}')
        for name, pin in release['files'].items():
            path = folder / name
            if path.is_symlink() or not path.is_file() or path.stat().st_size != pin['size']:
                raise ValueError(f'Invalid LunaHook file: {name}')
            with path.open('rb') as source:
                checked_stream(source, pin, name)
        return folder

    def stage(self):
        release = self.releases[self.target]
        nonce = uuid.uuid4().hex
        stage = self.versions / ('.stage-' + nonce)
        key = self.target + '-' + nonce
        stage.mkdir(mode=0o700)
        try:
            archive = stage / 'archive.zip'
            with self.download(release['url']) as response, archive.open('xb') as output:
                checked_stream(response, release, 'LunaHook release archive', output, progress=True)
            with zipfile.ZipFile(archive) as package:
                names = package.namelist()
                for name, pin in release['files'].items():
                    if 'deb' in pin:
                        continue
                    if 'member' in pin:
                        member = pin['member']
                        info = package.getinfo(member)
                        if (names.count(member) != 1 or info.file_size != pin['size']
                                or stat.S_ISLNK(info.external_attr >> 16)):
                            raise ValueError(f'Invalid archive member for {name}')
                        source = package.open(info)
                    else:
                        source = (BUNDLE / 'notices' / name).open('rb')
                    with source, (stage / name).open('xb') as output:
                        checked_stream(source, pin, name, output)
                        output.flush()
                        os.fsync(output.fileno())
            archive.unlink()
            if 'provider' in release:
                provider = release['provider']
                with self.download(provider['url']) as response, archive.open('xb') as output:
                    checked_stream(response, provider, 'Text helper package', output, progress=True)
                extract_provider(archive, stage, release['files'])
                archive.unlink()
            write_json(stage / 'manifest.json', release)
            stage.rename(self.versions / key)
            sync_dir(self.versions)
            return key
        finally:
            if stage.exists():
                shutil.rmtree(stage)

    def cleanup(self, state):
        keep = {state['active'], state['previous'], state['staged']}
        for path in self.versions.iterdir():
            if path.name in keep:
                continue
            if GENERATION.fullmatch(path.name) or re.fullmatch(r'\.stage-[0-9a-f]{32}', path.name):
                if path.is_symlink():
                    path.unlink()
                else:
                    shutil.rmtree(path)

    def run(self, action):
        if action not in ACTIONS:
            raise ValueError('Unknown LunaHook management operation')
        if action in ('status', 'update', 'remove') and not self.root.exists():
            if self.root.resolve() != self.root:
                raise ValueError('Managed LunaHook directory contains a symbolic link')
            return {'status': 'absent'}
        if action == 'status':
            if not self.state()['active']:
                return {'status': 'absent'}
            # Read the pointer again after taking the same shared lock used by hook sessions.
            with locked(self.session_lock, fcntl.LOCK_SH):
                state = self.state()
                if not state['active']:
                    return {'status': 'absent'}
                path = self.verify(state['active'])
                return {'status': 'ready', 'version': state['active'].split('-')[0], 'path': str(path),
                        'recommended': self.target, 'staged': state['staged'], 'previous': state['previous']}
        directory(self.root.parent)
        try:
            with locked(self.writer_lock, fcntl.LOCK_EX):
                directory(self.versions)
                return self.change(action, EMPTY.copy() if action == 'remove' else self.state())
        except BlockingIOError as error:
            raise ValueError('Another Novelty process is managing LunaHook. Retry shortly.') from error

    def change(self, action, state):
        active = state['active']
        if action == 'remove':
            try:
                with locked(self.session_lock, fcntl.LOCK_EX):
                    self.pointer.unlink(missing_ok=True)
                    sync_dir(self.root)
                    self.cleanup(EMPTY)
                    for path in (self.versions, self.root):
                        try:
                            path.rmdir()
                        except OSError as error:
                            if error.errno != errno.ENOTEMPTY:
                                raise
                    return {'status': 'removed'}
            except BlockingIOError as error:
                raise ValueError('Close the active hook session before removing LunaHook') from error
        self.cleanup(state)
        if action == 'rollback':
            key = state['previous']
            if not key:
                raise ValueError('No previous LunaHook installation is available')
            self.verify(key)
            hold = self.target
        else:
            if action == 'update' and (not active or state['hold'] == self.target):
                return {'status': 'held' if active else 'absent'}
            if active and active.split('-')[0] not in self.releases:
                raise ValueError('The active tool needs a different Novelty compatibility catalog')
            if active and active.split('-')[0] == self.target:
                try:
                    path = self.verify(active)
                    return {'status': 'ready', 'path': str(path)}
                except (OSError, ValueError):
                    pass  # Publish a new verified directory; a session can still own the old one.
            key = None
            for candidate in (state['staged'], state['previous']):
                if not candidate or candidate.split('-')[0] != self.target:
                    continue
                try:
                    self.verify(candidate)
                    key = candidate
                    break
                except (OSError, ValueError):
                    continue
            if not key:
                key = self.stage()
            if state['staged'] != key or state['hold']:
                state.update(staged=key, hold=None)
                write_json(self.pointer, state)
            hold = None
        try:
            with locked(self.session_lock, fcntl.LOCK_EX):
                previous = active
                if active:
                    try:
                        self.verify(active)
                    except (OSError, ValueError):
                        previous = state['previous']
                state.update(active=key, previous=previous if previous != key else None, staged=None, hold=hold)
                write_json(self.pointer, state)
                self.cleanup(state)
        except BlockingIOError as error:
            if action == 'rollback':
                raise ValueError('Close the active hook session before rolling back LunaHook') from error
            return {'status': 'staged', 'version': self.target}
        return {'status': 'ready', 'path': str(self.versions / key)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app_data', type=Path, help="Novelty's application data directory")
    parser.add_argument('action', choices=ACTIONS)
    args = parser.parse_args()
    try:
        store = ToolStore(args.app_data, read_json(BUNDLE / 'catalog.json'),
                          direct=os.environ.get('NOVELTY_LUNAHOST') == 'direct')
        print(json.dumps(store.run(args.action)))
    except (OSError, ValueError, KeyError, RuntimeError, zipfile.BadZipFile, tarfile.TarError, EOFError) as error:
        sys.exit(f'LunaHook: {error}')


if __name__ == '__main__':
    main()
