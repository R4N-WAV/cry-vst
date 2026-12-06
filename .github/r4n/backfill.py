#!/usr/bin/env python3
"""One-time release backfill, run by .github/workflows/r4n-backfill.yml (GitHub Actions, gh CLI available).

Reads .github/r4n/backfill.json. Each entry is either

  {"mode": "copy", "fromTag": "latest", "tag": "v1.0.0", "commit": "<sha the files were built from>",
   "title": "...", "notes": "...", "prerelease": false,
   "assets": {"New-Name-1.0.0.exe": "Old-Name.exe", ...},          # identical bytes, new names
   "manifest": {<r4n_manifest.py make options without --installer/--bundle-zip/--portable/--out>},
   "installer": "New-Name-1.0.0.exe", "portable": "New-Name-1.0.0.zip" (or omit and use "bundleFromInstaller": true)}

  {"mode": "annotate", "tag": "v1.1.0", "rename": {"Old.exe": "New.exe"}, "manifest": {...}, "installer": "New.exe",
   "bundleFromInstaller": true}     # existing release: normalise asset names, add r4n-manifest.json

"copy" creates the new release as a draft, uploads, downloads again and compares SHA-256, then publishes. It
never touches a release that already exists. "annotate" only renames assets and adds the manifest; the
package bytes stay as they are.
"""
import hashlib, json, os, shutil, subprocess, sys, tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = os.environ["GITHUB_REPOSITORY"]


def run(*cmd, capture=False):
    print("+", " ".join(cmd), flush=True)
    r = subprocess.run(cmd, check=True, capture_output=capture, text=True)
    return r.stdout if capture else None


def sha(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for c in iter(lambda: f.read(1 << 20), b""):
            h.update(c)
    return h.hexdigest()


def release(tag):
    r = subprocess.run(["gh", "api", f"repos/{REPO}/releases/tags/{tag}"], capture_output=True, text=True)
    return json.loads(r.stdout) if r.returncode == 0 else None


def manifest_args(e, work):
    m = e["manifest"]
    args = ["python3", str(HERE / "r4n_manifest.py"), "make"]
    for k, v in m.items():
        args += [f"--{k}", str(v)]
    args += ["--installer", str(work / e["installer"])]
    if e.get("bundleFromInstaller"):
        args += ["--bundle-from-installer"]
    else:
        args += ["--bundle-zip", str(work / e["portable"]), "--portable", str(work / e["portable"])]
    args += ["--out", str(work / "r4n-manifest.json")]
    return args


def copy(e):
    if release(e["tag"]):
        print(f"{e['tag']} already exists: skipped (releases are immutable)")
        return
    work = Path(tempfile.mkdtemp())
    src = work / "src"
    run("gh", "release", "download", e["fromTag"], "--dir", str(src))
    for new, old in e["assets"].items():
        shutil.copyfile(src / old, work / new)
    run(*manifest_args(e, work))
    files = [work / n for n in e["assets"]] + [work / "r4n-manifest.json"]
    notes = work / "notes.md"
    notes.write_text(e["notes"], encoding="utf-8")
    pre = ["--prerelease"] if e.get("prerelease") else []
    # the tag may not exist yet: create it at the commit the files were built from
    run("gh", "release", "create", e["tag"], "--draft", "--target", e["commit"], *pre,
        "--title", e["title"], "--notes-file", str(notes), *map(str, files))
    check = work / "check"
    run("gh", "release", "download", e["tag"], "--dir", str(check))
    for f in files:
        if sha(f) != sha(check / f.name):
            sys.exit(f"uploaded {f.name} differs from the source bytes; {e['tag']} stays a draft")
        print(f"verified {f.name} {sha(f)}")
    run("gh", "release", "edit", e["tag"], "--draft=false")
    rel = release(e["tag"])
    tag_sha = run("gh", "api", f"repos/{REPO}/commits/{e['tag']}", "--jq", ".sha", capture=True).strip()
    if tag_sha != e["commit"]:
        sys.exit(f"tag {e['tag']} points at {tag_sha}, expected {e['commit']}")
    print(f"published {rel['html_url']}")


def annotate(e):
    rel = release(e["tag"])
    if not rel:
        sys.exit(f"{e['tag']} not found")
    names = {a["name"]: a["id"] for a in rel["assets"]}
    for old, new in e.get("rename", {}).items():
        if old in names:
            run("gh", "api", "-X", "PATCH", f"repos/{REPO}/releases/assets/{names[old]}", "-f", f"name={new}")
    work = Path(tempfile.mkdtemp())
    run("gh", "release", "download", e["tag"], "--dir", str(work), "--pattern", e["installer"])
    if e.get("portable"):
        run("gh", "release", "download", e["tag"], "--dir", str(work), "--pattern", e["portable"])
    run(*manifest_args(e, work))
    run("gh", "release", "upload", e["tag"], str(work / "r4n-manifest.json"), "--clobber")
    print(f"annotated {e['tag']}")


def main():
    cfg = json.loads((HERE / "backfill.json").read_text(encoding="utf-8"))
    for e in cfg["releases"]:
        {"copy": copy, "annotate": annotate}[e["mode"]](e)


if __name__ == "__main__":
    main()
