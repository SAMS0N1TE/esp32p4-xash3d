"""Stage the owner's Half-Life files in a new valve tree. Defaults to a dry run."""
import argparse
import hashlib
import shutil
import os
import tempfile
from pathlib import Path

FOLDERS = set("events gfx maps media models resource scripts sound sprites".split())
FORMATS = set("sc tga bmp lmp lst bsp nod mp3 txt mdl res ttf wav spr".split())
ROOT_FILES = set("""
credits.txt decals.wad default.cfg delta.lst fonts.wad game.cfg gfx.wad halflife.wad
language.cfg liblist.gam liquids.wad skill.cfg spserver.cfg titles.txt valve.rc xeno.wad
""".split())
REQUIRED = {"valve.rc", "halflife.wad", "maps/c0a0.bsp", "liblist.gam", "gfx.wad", "skill.cfg"}


def plan(source):
    result = {}
    for f in sorted(source.rglob("*")):
        rel = f.relative_to(source)
        name = rel.as_posix().lower()
        if len(rel.parts) == 1:
            if name not in ROOT_FILES and not name.endswith("_textscheme.txt"):
                continue
        elif rel.parts[0].lower() not in FOLDERS or f.suffix[1:].lower() not in FORMATS:
            continue
        if not f.is_file() or f.is_symlink() or not f.resolve().is_relative_to(source):
            raise ValueError(f"Expected an ordinary file under valve: {rel}")
        if name in result:
            raise ValueError(f"Duplicate FAT name: {rel}")
        result[name] = f
    missing = REQUIRED.difference(result)
    if missing:
        raise ValueError(f"Missing game files: {sorted(missing)}")
    return result


def digest(f):
    with f.open("rb") as src:
        return hashlib.file_digest(src, "sha256").digest()


def prepare_card(source, root, progress=lambda text: None):
    """Resume a partial installation. Leave saves and unrelated files alone."""
    source, root = source.resolve(strict=True), root.resolve(strict=True)
    if not root.is_dir() or root.is_relative_to(source) or source.is_relative_to(root):
        raise ValueError("Select a separate card root.")
    files = plan(source)
    tree = root / "valve"
    missing = []
    for index, (name, src) in enumerate(files.items()):
        if index % 64 == 0:
            progress(f"Checking card   {index} / {len(files)}")
        out = tree / name
        if out.resolve() != out or out.is_symlink():
            raise ValueError(f"Unexpected link on card at {name}")
        if not out.exists():
            missing.append(name)
        elif not out.is_file() or digest(out) != digest(src):
            raise ValueError(f"Different file on card at valve/{name}. No files changed. "
                             "Use a separate card or back up and move the existing valve folder first.")
    size = sum(files[name].stat().st_size for name in missing)
    if missing and shutil.disk_usage(root).free < size + len(missing) * 131072 + 16 * 2**20:
        raise ValueError("Not enough space for the game and saves.")
    for index, name in enumerate(sorted(missing, key=lambda n: n == "maps/c0a0.bsp")):
        if index % 16 == 0:
            progress(f"Copying and verifying   {index} / {len(missing)}")
        src, out = files[name], tree / name
        out.parent.mkdir(parents=True, exist_ok=True)
        if out.resolve() != out:
            raise ValueError(f"Unexpected link on card at {name}")
        # A cancelled transfer must never leave a partial game file.
        with tempfile.NamedTemporaryFile(dir=out.parent, delete=False) as writer:
            tmp = Path(writer.name)
            try:
                with src.open("rb") as reader:
                    shutil.copyfileobj(reader, writer)
                writer.close()
                if digest(tmp) != digest(src):
                    raise IOError(f"Verification failed at {name}")
                if os.name == "nt":
                    tmp.rename(out)  # Windows rename refuses an existing destination.
                else:
                    os.link(tmp, out)
            finally:
                writer.close()
                tmp.unlink(missing_ok=True)
    return len(files), len(missing)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("valve", type=Path, help="Installed Steam valve directory")
    cli.add_argument("--copy-to", type=Path, help="Existing destination root without valve or game saves")
    args = cli.parse_args()
    source = args.valve.resolve(strict=True)
    files = plan(source)
    size = sum(f.stat().st_size for f in files.values())
    print(f"{len(files)} files, {size / 2**20:.1f} MiB")
    if not args.copy_to:
        print("Dry run. No files written.")
        return
    root = args.copy_to.resolve(strict=True)
    if root.is_relative_to(source) or source.is_relative_to(root / "valve"):
        cli.error("Choose a separate destination.")
    names = {p.name.casefold() for p in root.iterdir()}
    if names & {"valve", "lakeshark-half-life", "lakeshark-half-life-checks"}:
        cli.error("Existing game data found. No files written.")
    if shutil.disk_usage(root).free < size + len(files) * 131072:
        cli.error("Insufficient free space allowing for allocation units.")
    tree = root / "valve"
    tree.mkdir()
    # Place the launch map last so a partial copy normally fails the boot check.
    for name in sorted(files, key=lambda n: n == "maps/c0a0.bsp"):
        src, out = files[name], tree / name
        out.parent.mkdir(parents=True, exist_ok=True)
        with src.open("rb") as reader, out.open("xb") as writer:
            shutil.copyfileobj(reader, writer)
        if digest(src) != digest(out):
            raise IOError(f"Verification failed: {name}")
    print("Verified every staged file with SHA-256.")


if __name__ == "__main__":
    main()
