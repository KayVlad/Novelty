#!/usr/bin/env python3
"""Novelty's per-user release installer and signed update helper (Python 3.9+)."""
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.request

REPO = "KayVlad/Novelty"
LATEST = f"https://api.github.com/repos/{REPO}/releases/latest"
ASSET = "Novelty-linux-x86_64.tar.gz"
MANIFEST = "Novelty-update.json"
MAX_PACKAGE = 64 * 1024 * 1024
PUBLIC_KEY = b"""-----BEGIN PUBLIC KEY-----
MCowBQYDK2VwAyEAppwtqTgUn0cZmV0ORrzk8Hgjt0OI53XWEuCkd4ZgCJo=
-----END PUBLIC KEY-----
"""
WRAPPER = b'''#!/bin/sh
set -eu
app=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
exec python3 -I "$app/current/share/novelty/update.py" launch "$@"
'''


def version(value):
    if not isinstance(value, str) or not re.fullmatch(r"v(?:0|[1-9][0-9]{0,5})(?:\.(?:0|[1-9][0-9]{0,5})){2}", value):
        raise ValueError("Expected a stable vX.Y.Z release")
    return tuple(map(int, value[1:].split(".")))


def atomic(path, data, mode=0o600):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as out:
        os.fchmod(out.fileno(), mode)
        out.write(data)
        out.flush()
        os.fsync(out.fileno())
    os.replace(out.name, path)


def switch(root, tag):
    version(tag)
    dest = root / "releases" / tag
    if not (dest / "bin/novelty").is_file() or dest.is_symlink():
        raise ValueError("Missing Novelty release")
    link = root / ".switch"
    link.unlink(missing_ok=True)
    link.symlink_to("releases/" + tag)
    os.replace(link, root / "current")
    fd = os.open(root, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def fetch(url, limit):
    request = urllib.request.Request(url, headers={"User-Agent": "Novelty-Updater",
                                                   "Accept": "application/vnd.github+json" if url == LATEST else "*/*"})
    with urllib.request.urlopen(request, timeout=12) as response:
        if not response.url.startswith("https://"):
            raise ValueError("Insecure release redirect")
        data = response.read(limit + 1)
    if len(data) > limit:
        raise ValueError("Release asset too large")
    return data


def verify_manifest(folder, tag):
    version(tag)
    manifest = folder / MANIFEST
    signature = folder / (MANIFEST + ".sig")
    if manifest.stat().st_size > 2048 or signature.stat().st_size != 64:
        raise ValueError("Invalid update signature or manifest")
    with tempfile.NamedTemporaryFile() as key:
        key.write(PUBLIC_KEY)
        key.flush()
        result = subprocess.run(["openssl", "pkeyutl", "-verify", "-rawin", "-pubin",
                                 "-inkey", key.name, "-in", manifest, "-sigfile", signature],
                                capture_output=True, timeout=8)
    if result.returncode:
        raise ValueError("Invalid Novelty release signature")
    info = json.loads(manifest.read_bytes())
    if (info["version"] != tag or info["asset"] != ASSET or
            not 0 < info["size"] <= MAX_PACKAGE or not re.fullmatch("[0-9a-f]{64}", info["sha256"])):
        raise ValueError("Unexpected release manifest")
    return info


def verify_package(folder, info):
    package = folder / ASSET
    if (package.stat().st_size != info["size"] or
            hashlib.sha256(package.read_bytes()).hexdigest() != info["sha256"]):
        raise ValueError("Release checksum mismatch")
    return package


def unpack(package, dest):
    # Extract regular files individually, never links, devices or application data.
    total = 0
    with tarfile.open(package, "r|gz") as archive:
        for index, member in enumerate(archive):
            parts = member.name.split("/")
            if (index >= 1024 or len(member.name) > 512 or parts[0] != "Novelty" or
                    any(p in ("", ".", "..") for p in parts) or not (member.isdir() or member.isreg())):
                raise ValueError("Invalid release path")
            if member.isdir():
                continue
            if (member.name not in ("Novelty/bin/novelty", "Novelty/bin/novelty-text-companion.exe")
                    and not member.name.startswith("Novelty/share/novelty/")):
                raise ValueError("Unexpected release file")
            total += member.size
            if member.size < 0 or total > 192 * 1024 * 1024:
                raise ValueError("Expanded release too large")
            target = dest.joinpath(*parts[1:])
            target.parent.mkdir(parents=True, exist_ok=True)
            with archive.extractfile(member) as source, target.open("xb") as out:
                shutil.copyfileobj(source, out)
                os.fchmod(out.fileno(), 0o755 if member.mode & 0o111 else 0o644)
                os.fsync(out.fileno())


def smoke(release, tag):
    for name in ("bin/novelty", "bin/novelty-text-companion.exe", "share/novelty/update.py",
                 "share/novelty/novelty.png", "share/novelty/install-ge.py",
                 "share/novelty/install-umu.py", "share/novelty/install-lunahook.py"):
        if not (release / name).is_file():
            raise ValueError("Incomplete Novelty package")
    with tempfile.TemporaryDirectory() as home:
        env = dict(os.environ, HOME=home, XDG_CONFIG_HOME=home, XDG_DATA_HOME=home,
                   XDG_CACHE_HOME=home, NOVELTY_TEST_APP_DATA_DIR=home + "/data")
        binary = release / "bin/novelty"
        reported = subprocess.check_output([binary, "--version"], env=env, timeout=8)
        if reported.decode().strip() != "Novelty " + tag[1:]:
            raise ValueError("Package version mismatch")
        os.mkdir(home + "/games")
        subprocess.run([binary, "--root", home + "/games", "--list"], check=True,
                       capture_output=True, env=env, timeout=15)


def install(root, release, tag):
    """First install or explicit reinstall from the checksum-pinned shell installer."""
    version(tag)
    smoke(release, tag)
    with (root / ".use.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        for directory in ("releases", "bin", ".updates"):
            (root / directory).mkdir(exist_ok=True)
        if (root / ".novelty-managed").exists() and version((root / "current").resolve().name) > version(tag):
            raise ValueError("A newer version of Novelty is already installed")
        dest = root / "releases" / tag
        if dest.exists():
            smoke(dest, tag)
        else:
            os.rename(release, dest)
        atomic(root / ".novelty-managed", b"1\n")
        switch(root, tag)
        atomic(root / "bin/novelty", WRAPPER, 0o755)
        for item in ("pending", "trial", "failed"):
            (root / ".updates" / item).unlink(missing_ok=True)


def automatic(root):
    settings = root / "bin/data/settings.json"
    if not settings.exists():
        return True
    try:
        return json.loads(settings.read_bytes()).get("autoAppUpdates", True) is True
    except (OSError, ValueError, AttributeError):
        return False


def check(root, manual=False, now=None):
    state = root / ".updates"
    current = (root / "current").resolve().name
    version(current)
    now = time.time() if now is None else now
    if not manual and not automatic(root):
        return {}
    with (state / "check.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        pending = state / "pending"
        if pending.exists():
            ready = json.loads(pending.read_bytes())
            if version(ready["tag"]) > version(current):
                if manual and not ready["manual"]:
                    atomic(pending, json.dumps(dict(ready, manual=True)).encode())
                return {"ready": ready["tag"]}
            pending.unlink()
        cache = state / "checked"
        if not manual and cache.exists() and 0 <= now - cache.stat().st_mtime < 86400:
            return {}
        atomic(cache, b"")
        release = json.loads(fetch(LATEST, 1024 * 1024))
        tag = release["tag_name"]
        if release.get("draft") or release.get("prerelease") or version(tag) <= version(current):
            return {"current": current}
        if not manual and (state / "failed").exists() and (state / "failed").read_text() == tag:
            return {}
        base = f"https://github.com/{REPO}/releases/download/{tag}/"
        names = {a["name"] for a in release["assets"] if a.get("state") == "uploaded"}
        if not {MANIFEST, MANIFEST + ".sig", ASSET} <= names:
            raise ValueError("This release has no signed Linux package")
        with tempfile.TemporaryDirectory(dir=state) as tmp:
            folder = Path(tmp)
            for name in (MANIFEST, MANIFEST + ".sig"):
                atomic(folder / name, fetch(base + name, 2048))
            info = verify_manifest(folder, tag)
            atomic(folder / ASSET, fetch(base + ASSET, info["size"]))
            unpack(verify_package(folder, info), folder / "test")
            smoke(folder / "test", tag)
            for name in (MANIFEST, MANIFEST + ".sig", ASSET):
                os.replace(folder / name, state / name)
            atomic(pending, json.dumps({"tag": tag, "manual": manual}).encode())
        return {"ready": tag}


def restore(root):
    state = root / ".updates"
    trial = json.loads((state / "trial").read_bytes())
    switch(root, trial["previous"])
    atomic(state / "failed", trial["tag"].encode())
    (state / "pending").unlink(missing_ok=True)
    (state / "trial").unlink()


def activate(root, lock, args):
    state = root / ".updates"
    if (state / "trial").exists():
        restore(root)
        return
    pending = state / "pending"
    if not pending.exists():
        return
    update = json.loads(pending.read_bytes())
    previous = (root / "current").resolve().name
    tag = update["tag"]
    if version(tag) <= version(previous) or not (automatic(root) or update["manual"]):
        return
    info = verify_manifest(state, tag)
    package = verify_package(state, info)
    dest = root / "releases" / tag
    with tempfile.TemporaryDirectory(dir=root / "releases") as tmp:
        candidate = Path(tmp) / "new"
        unpack(package, candidate)
        smoke(candidate, tag)
        if dest.exists():
            shutil.rmtree(dest)
        os.rename(candidate, dest)
    trial = state / "trial"
    atomic(trial, json.dumps({"tag": tag, "previous": previous}).encode())
    switch(root, tag)
    pending.unlink()
    # The child takes a shared lease before opening settings. Recovery waits
    # until all users, including detached game monitors, have gone away.
    fcntl.flock(lock, fcntl.LOCK_SH)
    child = subprocess.Popen([dest / "bin/novelty", *args], env=dict(os.environ, NOVELTY_UPDATE_TRIAL="1"))
    while trial.exists() and child.poll() is None:
        time.sleep(0.1)
    if not trial.exists():
        return True
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    restore(root)


def launch(root, args):
    state = root / ".updates"
    with (root / ".use.lock").open("a") as lock:
        if not args and ((state / "pending").exists() or (state / "trial").exists()):
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                if activate(root, lock, args):
                    return
            except BlockingIOError:
                pass  # Another launcher or game still needs this release.
            except Exception as error:
                print("Novelty update deferred:", error, file=sys.stderr)
                if (state / "trial").exists():
                    fcntl.flock(lock, fcntl.LOCK_EX)
                    restore(root)
                else:
                    (state / "pending").unlink(missing_ok=True)
        fcntl.flock(lock, fcntl.LOCK_SH)
        binary = root / "current/bin/novelty"
        os.execv(binary, [str(binary), *args])


def main():
    action, *args = sys.argv[1:]
    release = Path(__file__).resolve().parents[2]
    if action == "install":
        try:
            install(Path(args[0]), release, args[1])
        except BlockingIOError:
            raise RuntimeError("Close Novelty and running games, then run the installer again.") from None
        return
    root = release.parents[1]
    if not (root / ".novelty-managed").is_file():
        raise ValueError("Managed installation required")
    if action == "launch":
        launch(root, args)
    elif action == "check":
        print(json.dumps(check(root, "--manual" in args)))
    else:
        raise ValueError("Unknown update action")


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(str(exc), file=sys.stderr)
        sys.exit(1)
