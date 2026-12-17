import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

driver, fault_library = map(str, map(Path, sys.argv[1:]))

# Isolate personal locations even on hosts without a second writable filesystem.
with tempfile.TemporaryDirectory(prefix='novelty-import-personal-') as area:
    base = Path(area)
    root = base / 'Games'
    root.mkdir()
    home = base / 'Home'
    config = home / '.config'
    config.mkdir(parents=True)
    (config / 'user-dirs.dirs').write_text('XDG_PICTURES_DIR="$HOME/Personal/Photos"\n')
    env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(config),
               XDG_CACHE_HOME=str(home / '.cache'), XDG_DATA_HOME=str(home / '.local/share'))
    pictures = home / 'Personal/Photos'
    pictures.mkdir(parents=True)
    sentinel = pictures / 'photo.jpg'
    sentinel.write_bytes(b'preserve this')
    for folder in (pictures, pictures.parent, config):
        result = subprocess.run([driver, root, folder], env=env, capture_output=True, text=True, timeout=10)
        assert result.returncode == 1 and 'personal or system directory' in result.stderr, result
        assert sentinel.read_bytes() == b'preserve this' and not (root / folder.name).exists()
        with sqlite3.connect(root / '.novelty/library.sqlite') as db:
            assert db.execute('select count(*) from games').fetchone()[0] == 0
    game = pictures / 'Game'
    game.mkdir()
    (game / 'game.exe').write_bytes(b'game')
    result = subprocess.run([driver, root, game], env=env, capture_output=True, text=True, timeout=10)
    assert result.returncode == 0 and (root / 'Game/game.exe').is_file(), result
    assert sentinel.read_bytes() == b'preserve this'

with tempfile.TemporaryDirectory(prefix='novelty-import-destination-') as destination_area:
    destination_area = Path(destination_area)
    try:
        source_area = tempfile.TemporaryDirectory(prefix='novelty-import-source-', dir='/dev/shm')
    except OSError:
        print('SKIP: no second writable filesystem')
        sys.exit(77)
    with source_area as source_path:
        source_area = Path(source_path)
        if source_area.stat().st_dev == destination_area.stat().st_dev:
            print('SKIP: no second writable filesystem')
            sys.exit(77)
        for mode in ('success', 'fail', 'crash', 'cleanup', 'journal-cleanup'):
            root = destination_area / mode
            root.mkdir()
            source_parent = source_area / mode
            source = source_parent / 'Game'
            source.mkdir(parents=True)
            (source / 'game.exe').write_bytes(b'game executable')
            (source / 'Data').mkdir()
            (source / 'Data/asset.bin').write_bytes(b'asset data')
            marker = destination_area / (mode + '.marker')
            env = dict(os.environ, LD_PRELOAD=fault_library,
                       NOVELTY_TEST_IMPORT_FAULT=mode,
                       NOVELTY_TEST_IMPORT_SOURCE=str(source / 'game.exe'),
                       NOVELTY_TEST_IMPORT_MARKER=str(marker))
            wrapper = root / 'tools'
            wrapper.mkdir()
            cp = wrapper / 'cp'
            cp.write_text("""#!/bin/sh\nprintf '%s\\n' "$LD_LIBRARY_PATH" "$QT_PLUGIN_PATH" > "$NOVELTY_TEST_COPY_ENV"\nexec /usr/bin/cp "$@"\n""")
            cp.chmod(0o700)
            observed = root / 'copy-environment'
            env.update(PATH=str(wrapper) + ':' + env.get('PATH', ''),
                       NOVELTY_TEST_COPY_ENV=str(observed), NOVELTY_BUNDLED_LIB_DIR='/fake-bundle',
                       LD_LIBRARY_PATH='/fake-bundle/lib', QT_PLUGIN_PATH='/fake-bundle/plugins',
                       NOVELTY_ORIGINAL_LD_LIBRARY_PATH='/host/lib', NOVELTY_ORIGINAL_QT_PLUGIN_PATH='/host/plugins')
            result = subprocess.run([driver, root, source], env=env, capture_output=True, text=True, timeout=15)
            assert observed.read_text() == '/host/lib\n/host/plugins\n'
            assert marker.exists() and marker.read_text() == 'source-present\n', (mode, result.stderr)
            with sqlite3.connect(root / '.novelty/library.sqlite') as db:
                registered = db.execute('select count(*) from games').fetchone()[0]
            if mode in ('success', 'cleanup', 'journal-cleanup'):
                assert result.returncode == 0, result.stderr
                assert registered == 1 and result.stdout.startswith(str(root / 'Game') + '\n')
                assert (root / 'Game/game.exe').read_bytes() == b'game executable'
                assert (root / 'Game/Data/asset.bin').read_bytes() == b'asset data'
                assert not source.exists()
                if mode == 'journal-cleanup':
                    assert 'cleanup needs attention' in result.stdout and list((root / '.novelty/imports').glob('*.json'))
                if mode == 'cleanup':
                    originals = list(source_parent.glob('.novelty-moved-*'))
                    assert len(originals) == 1 and 'remains for review' in result.stdout
                    (originals[0] / 'game.exe').chmod(0o600)
                    assert (originals[0] / 'game.exe').read_bytes() == b'game executable'
            else:
                assert result.returncode == (1 if mode == 'fail' else 88), result.stderr
                assert registered == 0
                assert (source / 'game.exe').read_bytes() == b'game executable'
                assert (source / 'Data/asset.bin').read_bytes() == b'asset data'
                if mode == 'fail':
                    assert not (root / 'Game').exists()
        print('PASS: cross-filesystem import durability, interruption and cleanup failure')
