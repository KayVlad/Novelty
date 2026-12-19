#!/usr/bin/env python3
"""Prepare a signed GitHub release locally. No upload or tag creation."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile

import update

ROOT = Path(__file__).resolve().parents[1]


def package(build, out, key):
    tag = "v" + subprocess.check_output([build / "novelty", "--version"], text=True).strip().removeprefix("Novelty ")
    update.version(tag)
    public = subprocess.check_output(["openssl", "pkey", "-in", key, "-pubout"])
    if public != update.PUBLIC_KEY:
        raise ValueError("The signing key does not match the pinned Novelty release key")
    if out.exists() and any(out.iterdir()):
        raise ValueError("Choose an empty output directory")
    out.mkdir(parents=True, exist_ok=True)
    package = out / update.ASSET
    with tempfile.TemporaryDirectory() as tmp:
        release = Path(tmp) / "Novelty"
        share = release / "share/novelty"
        share.mkdir(parents=True)
        (release / "bin").mkdir()
        for name in ("novelty", "novelty-text-companion.exe"):
            shutil.copy2(build / name, release / "bin" / name)
        for name in ("install-umu.py", "install-ge.py", "install-lunahook.py", "update.py"):
            shutil.copy2(ROOT / "scripts" / name, share / name)
        shutil.copytree(ROOT / "scripts/lunahook", share / "lunahook", ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))
        shutil.copy2(ROOT / "assets/novelty.png", share)
        shutil.copy2(ROOT / "docs/lunahook.md", share)
        update.smoke(release, tag)
        with tarfile.open(package, "w:gz") as archive:
            archive.add(release, "Novelty")
    digest = hashlib.sha256(package.read_bytes()).hexdigest()
    manifest = out / update.MANIFEST
    manifest.write_text(json.dumps({"version": tag, "asset": update.ASSET, "size": package.stat().st_size,
                                    "sha256": digest}, sort_keys=True) + "\n")
    subprocess.run(["openssl", "pkeyutl", "-sign", "-rawin", "-inkey", key,
                    "-in", manifest, "-out", str(manifest) + ".sig"], check=True)
    update.verify_package(out, update.verify_manifest(out, tag))
    (out / "SHA256SUMS").write_text(f"{digest}  {update.ASSET}\n")
    script = (ROOT / "install.sh").read_text()
    script = re.sub(r"(?m)^version=.*$", "version=" + tag[1:], script)
    script = re.sub(r"(?m)^sha256=.*$", "sha256=" + digest, script)
    (out / "install.sh").write_text(script)
    (out / "install.sh").chmod(0o755)
    print(f"Prepared {tag} in {out}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--key", type=Path, default=Path.home() / ".config/novelty-release/signing.pem")
    args = parser.parse_args()
    package(args.build.resolve(), args.output.resolve(), args.key)
