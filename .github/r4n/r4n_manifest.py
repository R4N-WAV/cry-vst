#!/usr/bin/env python3
"""R4N release manifest tool (schema 1).

Every R4N plugin release carries an ``r4n-manifest.json`` next to its packages. The manifest is generated
from the final packaged files of that exact build: the installer the launcher runs, the VST3 bundle that
installer puts on disk (file by file, with SHA-256) and optional extras (portable zip, artwork, previews).
The R4N catalog workflow checks it against the uploaded release assets and signs it into the catalog feed.

    python r4n_manifest.py make   --product-id r4n.kural --display-name Kural ... --out r4n-manifest.json
    python r4n_manifest.py verify --manifest r4n-manifest.json --vst3-dir "C:/Program Files/Common Files/VST3"

Standard library only (runs on GitHub's Windows and Linux runners without installing anything).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path, PurePosixPath

SCHEMA = 1
SEMVER = re.compile(r"^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:-([0-9A-Za-z.-]+))?(?:\+[0-9A-Za-z.-]+)?$")
PRODUCT_ID = re.compile(r"^[a-z0-9]+(\.[a-z0-9-]+)+$")
UNINSTALL_KEY = re.compile(r"^(\{[0-9A-Fa-f-]{36}\}_is1|[A-Za-z0-9 ._-]{1,64})$")
FAMILIES = ("inno", "nsis", "xsetup")
CATEGORIES = ("Instrument", "Effect")


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def asset(path: Path) -> dict:
    return {"name": path.name, "sha256": sha256_file(path), "size": path.stat().st_size}


def bundle_files_from_dir(bundle_dir: Path) -> list[dict]:
    if not bundle_dir.is_dir():
        sys.exit(f"bundle folder not found: {bundle_dir}")
    files = []
    for p in sorted(bundle_dir.rglob("*")):
        if p.is_file():
            rel = PurePosixPath(bundle_dir.name, *p.relative_to(bundle_dir).parts)
            files.append({"root": "vst3", "path": str(rel), "sha256": sha256_file(p), "size": p.stat().st_size})
    if not files:
        sys.exit(f"bundle folder is empty: {bundle_dir}")
    return files


def bundle_files_from_zip(zip_path: Path, bundle_name: str) -> list[dict]:
    """Hash the files of <bundle_name>/ inside a portable zip (wherever the bundle folder sits in it)."""
    files = []
    with zipfile.ZipFile(zip_path) as z:
        for info in sorted(z.infolist(), key=lambda i: i.filename):
            if info.is_dir():
                continue
            parts = PurePosixPath(info.filename.replace("\\", "/")).parts
            if bundle_name not in parts:
                continue
            rel = PurePosixPath(*parts[parts.index(bundle_name):])
            h = hashlib.sha256()
            with z.open(info) as f:
                for chunk in iter(lambda: f.read(1 << 20), b""):
                    h.update(chunk)
            files.append({"root": "vst3", "path": str(rel), "sha256": h.hexdigest(), "size": info.file_size})
    if not files:
        sys.exit(f"{bundle_name} not found inside {zip_path}")
    return files


def bundle_files_from_installer(installer: Path, family: str, bundle_name: str) -> list[dict]:
    """Unpack an Inno Setup (innoextract) or NSIS (7z) installer and hash the bundle it carries."""
    with tempfile.TemporaryDirectory() as tmp:
        if family == "inno":
            subprocess.run(["innoextract", "-s", "-d", tmp, str(installer)], check=True)
        elif family == "nsis":
            subprocess.run(["7z", "x", "-y", f"-o{tmp}", str(installer)], check=True, stdout=subprocess.DEVNULL)
        else:
            sys.exit("only inno and nsis installers can be unpacked here")
        # the Cry NSIS script unpacks into "<bundle>.new" and renames it into place after the old one is moved
        found = [p for p in Path(tmp).rglob("*") if p.is_dir() and p.name in (bundle_name, bundle_name + ".new")]
        if len(found) != 1:
            sys.exit(f"expected exactly one {bundle_name} folder inside the installer, found {len(found)}")
        staged = Path(tmp) / "_bundle" / bundle_name
        staged.parent.mkdir()
        found[0].rename(staged)
        return bundle_files_from_dir(staged)


def cmd_make(a: argparse.Namespace) -> None:
    if not SEMVER.match(a.version):
        sys.exit(f"not a semantic version: {a.version}")
    if not PRODUCT_ID.match(a.product_id):
        sys.exit(f"bad product id: {a.product_id}")
    if not UNINSTALL_KEY.match(a.uninstall_key):
        sys.exit(f"bad uninstall key: {a.uninstall_key}")
    if not re.fullmatch(r"[0-9a-f]{40}", a.commit):
        sys.exit("--commit must be a full 40-character commit SHA")
    installer = Path(a.installer)
    sources = [x for x in (a.bundle_dir, a.bundle_zip, a.bundle_from_installer) if x]
    if len(sources) != 1:
        sys.exit("give exactly one of --bundle-dir, --bundle-zip, --bundle-from-installer")
    if a.bundle_dir:
        files = bundle_files_from_dir(Path(a.bundle_dir))
        if Path(a.bundle_dir).name != a.bundle_name:
            sys.exit(f"--bundle-dir must end in {a.bundle_name}")
    elif a.bundle_zip:
        files = bundle_files_from_zip(Path(a.bundle_zip), a.bundle_name)
    else:
        files = bundle_files_from_installer(installer, a.family, a.bundle_name)

    inst = asset(installer)
    channel = a.channel or ("beta" if SEMVER.match(a.version).group(4) else "stable")
    m = {
        "schema": SCHEMA,
        "productId": a.product_id,
        "displayName": a.display_name,
        "description": a.description,
        "category": a.category,
        "version": a.version,
        "buildId": f"{a.product_id}@{a.version}+{a.commit[:12]}.{inst['sha256'][:12]}",
        "channel": channel,
        "platform": "win-x64",
        "sourceRepo": a.repo,
        "sourceCommit": a.commit,
        "minLauncherVersion": a.min_launcher,
        "minWindowsBuild": a.min_windows_build,
        "method": "installer",
        "installer": {**inst, "family": a.family, "uninstallKey": a.uninstall_key, "scope": "machine"},
        "bundle": {"name": a.bundle_name, "root": "vst3"},
        "files": files,
    }
    if a.portable:
        m["portable"] = asset(Path(a.portable))
    if a.artwork:
        m["artwork"] = asset(Path(a.artwork))
    previews = []
    for spec in a.preview or []:
        title, _, path = spec.partition("=")
        previews.append({"title": title, **asset(Path(path))})
    if previews:
        m["previews"] = previews
    out = json.dumps(m, indent=2, ensure_ascii=False) + "\n"
    Path(a.out).write_text(out, encoding="utf-8", newline="\n")
    print(f"{a.out}: {a.product_id} {a.version} ({channel}), {len(files)} bundle files, installer {inst['sha256']}")


def cmd_verify(a: argparse.Namespace) -> None:
    m = json.loads(Path(a.manifest).read_text(encoding="utf-8"))
    root = Path(a.vst3_dir)
    bad = 0
    for f in m["files"]:
        p = root.joinpath(*PurePosixPath(f["path"]).parts)
        if not p.is_file():
            print(f"MISSING  {p}")
            bad += 1
        elif sha256_file(p) != f["sha256"]:
            print(f"DAMAGED  {p}")
            bad += 1
    bundle = root / m["bundle"]["name"]
    listed = {str(root.joinpath(*PurePosixPath(f["path"]).parts)).lower() for f in m["files"]}
    extra = [p for p in bundle.rglob("*") if p.is_file() and str(p).lower() not in listed] if bundle.is_dir() else []
    for p in extra:
        print(f"EXTRA    {p}")
    print(f"{m['productId']} {m['version']}: {len(m['files']) - bad}/{len(m['files'])} files verified, {len(extra)} extra")
    sys.exit(1 if bad or (extra and a.strict) else 0)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    mk = sub.add_parser("make", help="write r4n-manifest.json for one release")
    mk.add_argument("--product-id", required=True)
    mk.add_argument("--display-name", required=True)
    mk.add_argument("--description", required=True)
    mk.add_argument("--category", required=True, choices=CATEGORIES)
    mk.add_argument("--version", required=True)
    mk.add_argument("--channel", choices=("stable", "beta"))
    mk.add_argument("--repo", required=True, help="owner/name of the source repository")
    mk.add_argument("--commit", required=True, help="full SHA the release was built from")
    mk.add_argument("--family", required=True, choices=FAMILIES)
    mk.add_argument("--installer", required=True)
    mk.add_argument("--uninstall-key", required=True)
    mk.add_argument("--bundle-name", required=True, help="e.g. Kural.vst3")
    mk.add_argument("--bundle-dir")
    mk.add_argument("--bundle-zip")
    mk.add_argument("--bundle-from-installer", action="store_true")
    mk.add_argument("--portable")
    mk.add_argument("--artwork")
    mk.add_argument("--preview", action="append", help="Title=path/to/audio.wav (repeatable)")
    mk.add_argument("--min-launcher", default="1.0.0")
    mk.add_argument("--min-windows-build", type=int, default=17763)
    mk.add_argument("--out", default="r4n-manifest.json")
    mk.set_defaults(fn=cmd_make)
    vf = sub.add_parser("verify", help="check an installed bundle against a manifest")
    vf.add_argument("--manifest", required=True)
    vf.add_argument("--vst3-dir", required=True)
    vf.add_argument("--strict", action="store_true", help="also fail on files the manifest does not list")
    vf.set_defaults(fn=cmd_verify)
    a = ap.parse_args()
    a.fn(a)


if __name__ == "__main__":
    main()
