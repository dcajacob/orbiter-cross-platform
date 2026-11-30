"""Bind an existing Linux vessel SDK to the relocated player and write its zip."""

import argparse
import hashlib
import json
from pathlib import Path
import tempfile
import zipfile


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def package(source, player, archive, output):
    engine = player / "engine"
    runtime = json.loads((engine / "runtime.json").read_text())
    metadata = json.loads((source / "sdk.json").read_text())
    for field in ("platform", "abi", "native_build"):
        if metadata[field] != runtime[field]:
            raise ValueError(f"Incompatible SDK and runtime {field}")
    files = {}
    for name, expected in metadata["files"].items():
        payload = (source / name).read_bytes()
        if hashlib.sha256(payload).hexdigest() != expected:
            raise ValueError(f"SDK input differs from its manifest: {name}")
        files[name] = payload
    cmake = "cmake/OrbiterSDKConfig.cmake"
    for name, expected in metadata["runtime_bindings"].items():
        current = digest(engine / name)
        if runtime["files"][name] != current or files[cmake].count(expected.encode()) != 1:
            raise ValueError(f"Cannot bind SDK to {name}")
        files[cmake] = files[cmake].replace(expected.encode(), current.encode())
        metadata["runtime_bindings"][name] = current
    files["PACKAGE-SDK.md"] = Path(__file__).with_name("SDK.md").read_bytes()
    metadata.pop("package_sha256", None)
    metadata.update(package=archive.name, package_source=runtime["source"], package_sha256=digest(archive))
    metadata["files"] = {name: hashlib.sha256(payload).hexdigest() for name, payload in files.items()}
    files["sdk.json"] = (json.dumps(metadata, indent=2) + "\n").encode()
    with tempfile.TemporaryDirectory(dir=output.parent) as work:
        temporary = Path(work) / output.name
        with zipfile.ZipFile(temporary, "w") as sdk:
            for name, payload in sorted(files.items()):
                info = zipfile.ZipInfo(name)
                info.create_system = 3
                info.external_attr = 0o100644 << 16
                sdk.writestr(info, payload, compress_type=zipfile.ZIP_DEFLATED)
        temporary.replace(output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source_sdk", type=Path)
    parser.add_argument("installed_player", type=Path)
    parser.add_argument("player_archive", type=Path)
    parser.add_argument("output_zip", type=Path)
    args = parser.parse_args()
    package(args.source_sdk, args.installed_player, args.player_archive, args.output_zip)
