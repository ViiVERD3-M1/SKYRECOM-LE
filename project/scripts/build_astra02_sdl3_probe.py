"""Build the isolated SDL3/Vulkan APK for SLDX-08."""
import argparse
import hashlib
import json
from pathlib import Path
import zipfile

from build_android_apk import AAPT2, ANDROID_JAR, APKSIGNER, D8, KEYSTORE, NDK_CLANG, ZIPALIGN, run, verify_elf

SOURCE = Path(__file__).resolve().parents[1] / "android" / "sdl3_probe"


def build(sdk, out, dxvk=None):
    manifest = json.loads((sdk / "sdk-manifest.json").read_text(encoding="utf-8"))
    for name, expected in manifest["files"].items():
        if hashlib.sha256((sdk / name).read_bytes()).hexdigest() != expected:
            raise ValueError(f"SDL SDK digest mismatch: {name}")

    out.mkdir(parents=True, exist_ok=True)
    libdir = sdk / "lib/arm64-v8a"
    library = out / "libmain.so"
    project = SOURCE.parents[1]
    candidate = project / "third_party/dxvk_candidate_v0_1"
    extras = []
    native_files = [libdir / "libSDL3.so", library]
    if dxvk:
        verify_elf(str(dxvk))
        extras = ["-DSLDX08_D3D9", f"-I{project / 'runtime/include/d3d9_shim'}",
                  f"-I{project / 'runtime/include'}", f"-I{candidate / 'include/directx'}",
                  str(SOURCE / "d3d9_probe.c"), str(dxvk)]
        native_files += [dxvk, candidate / "lib/arm64-v8a/libc++_shared.so"]
    run([NDK_CLANG, "--target=aarch64-linux-android28", "-std=c11", "-Wall", "-Wextra", "-Werror",
         "-shared", "-fPIC", "-Wl,--no-undefined", "-Wl,-z,max-page-size=16384",
         f"-I{sdk / 'include'}", str(SOURCE / "main.c"), f"-L{libdir}", *extras, "-lSDL3", "-o", str(library)])
    verify_elf(str(library))
    dex = out / "dex"
    dex.mkdir(exist_ok=True)
    run([D8, "--min-api", "28", "--lib", ANDROID_JAR, "--output", str(dex), str(sdk / "java/classes.jar")])
    base, aligned, apk = (str(out / name) for name in ("base.apk", "aligned.apk", "sldx08-sdl3-wsi-probe.apk"))
    run([AAPT2, "link", "-I", ANDROID_JAR, "--manifest", str(SOURCE / "AndroidManifest.xml"), "-o", base])
    with zipfile.ZipFile(base, "a") as package:
        package.write(dex / "classes.dex", "classes.dex")
        for native in native_files:
            package.write(native, f"lib/arm64-v8a/{native.name}")
        if dxvk:
            for notice in (candidate / "licenses").rglob("*"):
                if notice.is_file():
                    package.write(notice, "assets/licenses/dxvk/" + notice.relative_to(candidate / "licenses").as_posix())
        package.write(sdk / "LICENSE.txt", "assets/licenses/SDL3.txt")
    run([ZIPALIGN, "-f", "-P", "16", "4", base, aligned])
    run([APKSIGNER, "sign", "--ks", KEYSTORE, "--ks-pass", "pass:android", "--out", apk, aligned])
    run([APKSIGNER, "verify", "--verbose", apk])
    run([ZIPALIGN, "-c", "-P", "16", "4", apk])
    print(hashlib.sha256(Path(apk).read_bytes()).hexdigest(), apk)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sdk", type=lambda p: Path(p).resolve())
    parser.add_argument("out", type=lambda p: Path(p).resolve())
    parser.add_argument("--dxvk", type=lambda p: Path(p).resolve())
    args = parser.parse_args()
    build(args.sdk, args.out, args.dxvk)
