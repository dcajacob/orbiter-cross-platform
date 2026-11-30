"""Compare a player installation to its archive and check it for build paths."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tarfile


def audit(archive, root, forbidden):
    installed = {}
    entries = set()
    links = {}
    search_paths = {}
    total = 0
    overlap = max((len(value) for value in forbidden), default=1) - 1
    with subprocess.Popen(["zstd", "-qdc", "--", archive], stdout=subprocess.PIPE) as decoder:
        with tarfile.open(fileobj=decoder.stdout, mode="r|") as bundle:
            for member in bundle:
                name = Path(member.name)
                path = root / name
                if (name.is_absolute() or ".." in name.parts or member.name in entries
                        or not path.resolve(strict=True).is_relative_to(root)):
                    raise ValueError(f"Invalid archive path: {name}")
                entries.add(member.name)
                if member.isdir():
                    if not path.is_dir() or path.is_symlink():
                        raise ValueError(f"Expected installed directory: {name}")
                    continue
                if member.issym() or member.islnk():
                    target = Path(member.linkname)
                    if target.is_absolute():
                        raise ValueError(f"Absolute link: {name}")
                    if member.issym():
                        if not path.is_symlink() or path.readlink() != target:
                            raise ValueError(f"Installed link differs: {name}")
                    elif member.linkname not in installed or not path.samefile(root / target):
                        raise ValueError(f"Installed hard link differs: {name}")
                    links[member.name] = member.linkname
                elif member.isreg() and not path.is_symlink():
                    digest = hashlib.sha256()
                    tail = b""
                    with bundle.extractfile(member) as source:
                        while chunk := source.read(1024 * 1024):
                            sample = tail + chunk
                            if any(value in sample for value in forbidden):
                                raise ValueError(f"Build path in packaged file: {name}")
                            tail = sample[-overlap:] if overlap else b""
                            digest.update(chunk)
                    with path.open("rb") as source:
                        actual = hashlib.file_digest(source, "sha256").hexdigest()
                    if actual != digest.hexdigest() or (path.stat().st_mode ^ member.mode) & 0o111:
                        raise ValueError(f"Installed contents or executable bits differ: {name}")
                    installed[member.name] = actual
                else:
                    raise ValueError(f"Unexpected file type: {name}")
                total += path.stat().st_size
                with path.open("rb") as source:
                    if source.read(4) != b"\x7fELF":
                        continue
                dynamic = subprocess.check_output(["readelf", "-d", path], text=True)
                paths = [line.split("[", 1)[1].split("]", 1)[0] for line in dynamic.splitlines()
                         if "(RUNPATH)" in line or "(RPATH)" in line]
                if any(value != "$ORIGIN" and not value.startswith("$ORIGIN/")
                       for item in paths for value in item.split(":")):
                    raise ValueError(f"Unrelocatable ELF search path: {name}")
                search_paths[member.name] = paths
        if decoder.wait() != 0:
            raise ValueError("Invalid zstd stream")
    actual_entries = {path.relative_to(root).as_posix() for path in root.rglob("*")}
    if entries != actual_entries:
        raise ValueError(f"Archive and installed paths differ: {entries ^ actual_entries}")
    with archive.open("rb") as source:
        archive_hash = hashlib.file_digest(source, "sha256").hexdigest()
    return dict(archive=archive.name, archive_sha256=archive_hash, archive_bytes=archive.stat().st_size,
                installed_bytes=total, files_checked=len(installed) + len(links), entries_checked=len(entries),
                checked_for=[os.fsdecode(p) for p in forbidden], relative_links=links,
                elf_search_paths=search_paths, installed_sha256=installed)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("installation", type=Path)
    parser.add_argument("--forbid-path", action="append", default=[], metavar="PREFIX")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    result = audit(args.archive, args.installation.resolve(), [os.fsencode(p) for p in args.forbid_path])
    args.output.write_text(json.dumps(result, indent=2) + "\n")
