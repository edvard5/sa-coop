"""A release of the 8-player fork for the launcher (python tools/release.py notes.md [--upload]).

The launcher (SA-COOP.exe) reads the releases of edvard5/sa-coop, compares coop.asi's version with the newest tag and
fetches out of that release's SA-COOP.zip only the files that differ from the player's (HTTP ranges of the archive). So:
  - the archive keeps every unchanged file's entry as it was (same bytes, same time): the voices and the skin packs never
    come again, an update is the few MB of coop.asi, the server and the texts;
  - coop.pdb stays out (35 MB of each build, only for reading crash addresses here: build/release/bin keeps it);
  - folders have no entries of their own (the launcher refuses a name that ends in a slash).

It takes what tools/build.py built last (it builds nothing itself) and the assets of dist/SA-COOP-8players.zip, and
writes dist/release/SA-COOP.zip and dist/release/SA-COOP.exe. With --upload it publishes them as release v<version>
of edvard5/sa-coop with the GitHub CLI (gh auth login once).

notes.md is the release's text as the launcher shows it: a heading per list, an English one and a Russian one, e.g.
    ## What's new
    - **Car shop.** F6 buys a car and brings it to you.
    ## Что нового
    - **Автосалон.** F6 покупает машину и привозит её.
"""
import argparse
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = "edvard5/sa-coop"
BRANCH = "eight-players"
BIN = ROOT / "build" / "release" / "bin"
BASE = ROOT / "dist" / "SA-COOP-8players.zip"  # the first 8-player pack: the voices, skin packs and animation packs
OUT = ROOT / "dist" / "release"

# what comes from this build instead of the base archive
BUILT = {
    "coop.asi": BIN / "coop.dll",
    "coop/coop-server.exe": BIN / "coop-server.exe",
    "coop/loader/vorbisFile.dll": BIN / "vorbisFile.dll",
    "SA-COOP.exe": BIN / "SA-COOP.exe",  # the launcher updates itself in the game folder with the mod
}
LICENSES = {
    "coop/licenses/Opus.txt": ROOT / "third_party" / "opus" / "COPYING",
    "coop/licenses/RNNoise.txt": ROOT / "third_party" / "rnnoise" / "COPYING",
}
LEFT_OUT = {"coop/coop.pdb"}


def version():
    text = (ROOT / "src" / "common" / "config" / "version" / "Version.h").read_text(encoding="utf-8")
    return re.search(r'#define\s+COOP_VERSION_STR\s+"([\d.]+)"', text).group(1)


def texts():
    """package/ by the names in the archive: the guides, install.bat, the animation packs (texts in CRLF: Notepad of
    Windows 7 shows LF as one line)."""
    out = {}
    for f in (ROOT / "package").rglob("*"):
        if f.is_file():
            data = f.read_bytes()
            if f.suffix.lower() in (".txt", ".bat"):
                data = data.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
            out[f.relative_to(ROOT / "package").as_posix()] = data
    return out


def assemble():
    missing = [str(p) for p in list(BUILT.values()) + list(LICENSES.values()) if not p.exists()]
    if missing:
        sys.exit("not built yet (python tools/build.py client server loader launcher): " + ", ".join(missing))
    asi = BUILT["coop.asi"]
    if any(p.stat().st_mtime < asi.stat().st_mtime - 6 * 3600 for p in BUILT.values()):
        print("warning: some binaries are hours older than coop.asi: was everything built?")
    OUT.mkdir(parents=True, exist_ok=True)
    zpath = OUT / "SA-COOP.zip"
    fresh = {name: path.read_bytes() for name, path in BUILT.items()}
    fresh.update({name: path.read_bytes() for name, path in LICENSES.items()})
    fresh.update(texts())
    kept = changed = 0
    with zipfile.ZipFile(BASE) as base, zipfile.ZipFile(zpath.with_suffix(".tmp"), "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for info in base.infolist():
            name = info.filename
            if info.is_dir() or name in LEFT_OUT:
                continue
            data = base.read(info)
            if name in fresh:
                if fresh[name] != data:
                    continue
                del fresh[name]  # the same as before: its old entry, so its time tells the launcher it has it already
            z.writestr(info, data, compress_type=info.compress_type, compresslevel=9)  # its time and bytes as they were
            kept += 1
        for name, data in sorted(fresh.items()):
            z.writestr(zipfile.ZipInfo(name, date_time=_now()), data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
            changed += 1
    zpath.with_suffix(".tmp").replace(zpath)
    shutil.copy2(BUILT["SA-COOP.exe"], OUT / "SA-COOP.exe")
    with zipfile.ZipFile(zpath) as z:
        bad = z.testzip()
        if bad:
            sys.exit(f"the archive came broken at {bad}")
        names = z.namelist()
    assert len(names) == len(set(names)), "a name twice in the archive"
    size = zpath.stat().st_size
    print(f"{zpath.relative_to(ROOT)}: {len(names)} files ({kept} as in the base, {changed} of this build), {size / 2**20:.0f} MB")
    print("an update to it downloads about", f"{sum(len(v) for v in fresh.values()) / 2**20:.0f} MB (less once deflated)")
    return zpath


def _now():
    import time
    t = time.localtime()
    return (t.tm_year, t.tm_mon, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec & ~1)


def upload(zpath, notes, ver):
    gh = shutil.which("gh") or next((str(p) for p in [Path(r"C:\Program Files\GitHub CLI\gh.exe")] if p.exists()), None)
    if not gh:
        sys.exit("no GitHub CLI: winget install GitHub.cli, then gh auth login")
    tag = "v" + ver
    if subprocess.run([gh, "release", "view", tag, "--repo", REPO], capture_output=True).returncode == 0:
        sys.exit(f"{tag} is already released: raise COOP_VERSION_STR in src/common/config/version/Version.h and build again")
    pushed = subprocess.run(["git", "rev-parse", "HEAD", f"origin/{BRANCH}"], cwd=ROOT, capture_output=True, text=True).stdout.split()
    if len(pushed) != 2 or pushed[0] != pushed[1]:
        print(f"warning: HEAD is not what origin/{BRANCH} has: the tag goes on the pushed commit")
    r = subprocess.run([gh, "release", "create", tag, str(zpath), str(OUT / "SA-COOP.exe"), "--repo", REPO, "--target", BRANCH,
                        "--title", f"SA:COOP 8 players {ver}", "--notes-file", str(notes), "--latest"])
    if r.returncode:
        sys.exit("the release was not published")
    print(f"published https://github.com/{REPO}/releases/tag/{tag}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("notes", help="the release's text (markdown, an English and a Russian list)")
    ap.add_argument("--upload", action="store_true", help="publish it on GitHub with gh")
    args = ap.parse_args()
    notes = Path(args.notes)
    body = notes.read_text(encoding="utf-8")
    if not re.search(r"^#+ .*[А-Яа-яЁё]", body, re.M) or not re.search(r"^#+ [^А-Яа-яЁё\n]*$", body, re.M):
        print("warning: the notes should have an English heading and a Russian one (the launcher shows the player's language)")
    ver = version()
    print("version", ver)
    zpath = assemble()
    if args.upload:
        upload(zpath, notes, ver)
    return 0


if __name__ == "__main__":
    sys.exit(main())
