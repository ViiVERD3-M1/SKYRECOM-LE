"""Verify and stage the pinned SDL Android SDK for SLDX-08 development."""
import argparse
import hashlib
import io
import json
from pathlib import Path, PurePosixPath
import zipfile

from elftools.elf.elffile import ELFFile

VERSION = "3.4.20"
REVISION = "f00dc919ca35b9756316e86c4777392de442f9b2"
SHA256 = "535320e58f3bd7235b3e15f940595cdeeb9b8c0aa6b3810ff127345e3567d4da"
RELEASE = f"https://github.com/libsdl-org/SDL/releases/tag/release-{VERSION}"
HEADERS = "prefab/modules/SDL3-Headers/include/"
NATIVE = "prefab/modules/SDL3-shared/libs/android.arm64-v8a/"


def verify_elf(blob):
    elf = ELFFile(io.BytesIO(blob))
    loads = [segment for segment in elf.iter_segments() if segment["p_type"] == "PT_LOAD"]
    if elf["e_machine"] != "EM_AARCH64" or not loads:
        raise ValueError("SDL3 is not an ARM64 ELF shared library")
    for segment in loads:
        if segment["p_align"] < 16384 or (segment["p_vaddr"] - segment["p_offset"]) % 16384:
            raise ValueError("SDL3 ELF does not support 16 KiB pages")
    dynamic = elf.get_section_by_name(".dynamic")
    if any(tag.entry.d_tag == "DT_TEXTREL" or
           (tag.entry.d_tag == "DT_FLAGS" and tag.entry.d_val & 4) for tag in dynamic.iter_tags()):
        raise ValueError("SDL3 ELF contains text relocations")


def stage(archive, output):
    blob = archive.read_bytes()
    if hashlib.sha256(blob).hexdigest() != SHA256:
        raise ValueError("SDL Android release SHA-256 mismatch")
    with zipfile.ZipFile(io.BytesIO(blob)) as release:
        if release.read(".git-hash").decode().strip() != REVISION:
            raise ValueError("SDL Android release revision mismatch")
        assets = {"LICENSE.txt": release.read("LICENSE.txt")}
        with zipfile.ZipFile(io.BytesIO(release.read(f"SDL3-{VERSION}.aar"))) as aar:
            abi = json.loads(aar.read(NATIVE + "abi.json"))
            if abi["abi"] != "arm64-v8a" or abi["api"] > 28:
                raise ValueError(f"SDL3 Android ABI incompatible with baseline: {abi}")
            library = aar.read(NATIVE + "libSDL3.so")
            verify_elf(library)
            assets["lib/arm64-v8a/libSDL3.so"] = library
            assets["java/classes.jar"] = aar.read("classes.jar")
            for entry in aar.namelist():
                if entry.startswith(HEADERS) and entry.endswith(".h"):
                    assets["include/" + entry.removeprefix(HEADERS)] = aar.read(entry)
    for name, data in assets.items():
        path = PurePosixPath(name)
        if path.is_absolute() or ".." in path.parts or "\\" in name:
            raise ValueError(f"invalid SDL SDK member: {name}")
        target = output / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
    manifest = dict(version=VERSION, revision=REVISION, release=RELEASE,
                    release_sha256=SHA256, abi=abi,
                    files={name: hashlib.sha256(data).hexdigest() for name, data in sorted(assets.items())})
    (output / "sdk-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"Verified SDL {VERSION}, {abi['abi']}, API {abi['api']}, 16 KiB ELF, {len(assets)} files")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    stage(args.archive, args.output)
