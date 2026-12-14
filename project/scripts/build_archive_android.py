#!/usr/bin/env python3
"""
SKYRECOM LE — Build libskyrecom_archive.so (ZIP + 7z + RAR4 + RAR5 clean-room extractor)
for Android ARM64 (API 28+, 16 KiB aligned, zero TEXTREL).

Strictly permissive open-source licenses:
  - liblzma (XZ Utils v5.6.3): 0BSD (Zero-Clause BSD)
  - libarchive (v3.7.7): BSD-2-Clause (clean-room ZIP, 7zip, RAR4, RAR5)
  - zlib: Android NDK system -lz (Zlib license)
"""

import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
_sys.path.insert(0, _os.path.join(_SKYRECOM_WS, "project", "scripts"))
from toolchain_paths import SDK as _ANDROID_SDK
import os
import shutil
import subprocess
import sys
from elftools.elf.elffile import ELFFile

WORKSPACE   = _SKYRECOM_WS
SDK         = _ANDROID_SDK
NDK         = os.path.join(SDK, r"ndk\29.0.14206865")
TOOLCHAIN   = os.path.join(NDK, r"build\cmake\android.toolchain.cmake")
CLANG       = os.path.join(NDK, r"toolchains\llvm\prebuilt\windows-x86_64\bin\clang.exe")

XZ_SRC      = os.path.join(WORKSPACE, "project", "third_party", "xz")
LA_SRC      = os.path.join(WORKSPACE, "project", "third_party", "libarchive")
BUILD_ROOT  = os.path.join(WORKSPACE, "project", "third_party", "archive_build_arm64")
XZ_BUILD    = os.path.join(BUILD_ROOT, "xz")
LA_BUILD    = os.path.join(BUILD_ROOT, "libarchive")
STAGE_PREFIX = os.path.join(BUILD_ROOT, "install")

OUT_DIR     = os.path.join(WORKSPACE, "project", "third_party", "archive_android_arm64", "lib", "arm64-v8a")
OUT_SO      = os.path.join(OUT_DIR, "libskyrecom_archive.so")
JNI_SRC     = os.path.join(WORKSPACE, "project", "android", "jni", "skyrecom_archive_jni.c")


def run(cmd, cwd=None):
    print("+", " ".join(cmd), flush=True)
    res = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if res.returncode != 0:
        if res.stdout:
            print(res.stdout[-4000:])
        if res.stderr:
            print(res.stderr[-4000:])
        sys.exit(res.returncode)
    return res


def verify_elf(path):
    with open(path, "rb") as f:
        elf = ELFFile(f)
        align_ok = all(s["p_align"] == 0x4000 for s in elf.iter_segments() if s["p_type"] == "PT_LOAD")
        textrel = False
        soname = None
        needed = []
        dyn = elf.get_section_by_name(".dynamic")
        if dyn:
            for t in dyn.iter_tags():
                if t.entry.d_tag == "DT_TEXTREL" or (t.entry.d_tag == "DT_FLAGS" and (t.entry.d_val & 4)):
                    textrel = True
                elif t.entry.d_tag == "DT_SONAME":
                    soname = t.soname
                elif t.entry.d_tag == "DT_NEEDED":
                    needed.append(t.needed)
    print(f"ELF {os.path.basename(path)}: size={os.path.getsize(path):,} 16KiB={align_ok} textrel={textrel} soname={soname} needed={needed}")
    if not align_ok or textrel:
        sys.exit(1)


def main():
    os.makedirs(XZ_BUILD, exist_ok=True)
    os.makedirs(LA_BUILD, exist_ok=True)
    os.makedirs(STAGE_PREFIX, exist_ok=True)
    os.makedirs(OUT_DIR, exist_ok=True)

    # 1. Build static liblzma.a (0BSD)
    print("=== 1/3: Building liblzma.a (0BSD) for Android ARM64 ===", flush=True)
    run([
        "cmake", "-G", "Ninja",
        f"-S", XZ_SRC,
        f"-B", XZ_BUILD,
        f"-DCMAKE_TOOLCHAIN_FILE={TOOLCHAIN}",
        "-DANDROID_ABI=arm64-v8a",
        "-DANDROID_PLATFORM=android-28",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_POSITION_INDEPENDENT_CODE=ON",
        f"-DCMAKE_INSTALL_PREFIX={STAGE_PREFIX}",
        "-DBUILD_SHARED_LIBS=OFF",
        "-DBUILD_TESTING=OFF",
        "-DXZ_TOOL_XZ=OFF",
        "-DXZ_TOOL_XZDEC=OFF",
        "-DXZ_TOOL_LZMADEC=OFF",
        "-DXZ_TOOL_LZMAINFO=OFF",
        "-DXZ_TOOL_SCRIPTS=OFF",
        "-DXZ_DOC=OFF",
        "-DXZ_NLS=OFF",
        "-DXZ_CLMUL_CRC=OFF",
    ])
    run(["cmake", "--build", XZ_BUILD, "--target", "liblzma", "-j", "5"])
    run(["cmake", "--install", XZ_BUILD, "--component", "liblzma_Development"])

    lzma_lib = os.path.join(STAGE_PREFIX, "lib", "liblzma.a")
    lzma_inc = os.path.join(STAGE_PREFIX, "include")
    if not os.path.isfile(lzma_lib):
        # Fallback direct build dir check
        alt = os.path.join(XZ_BUILD, "liblzma.a")
        if os.path.isfile(alt):
            shutil.copy2(alt, lzma_lib)
        else:
            raise FileNotFoundError(f"liblzma.a not found at {lzma_lib}")

    # 2. Build static libarchive.a (BSD-2-Clause, ZIP + 7z + RAR4 + RAR5)
    print("=== 2/3: Building libarchive.a (BSD-2-Clause) for Android ARM64 ===", flush=True)
    run([
        "cmake", "-G", "Ninja",
        "-S", LA_SRC,
        "-B", LA_BUILD,
        "-DCMAKE_POLICY_VERSION_MINIMUM=3.5",
        f"-DCMAKE_TOOLCHAIN_FILE={TOOLCHAIN}",
        "-DANDROID_ABI=arm64-v8a",
        "-DANDROID_PLATFORM=android-28",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_POSITION_INDEPENDENT_CODE=ON",
        f"-DCMAKE_INSTALL_PREFIX={STAGE_PREFIX}",
        "-DBUILD_SHARED_LIBS=OFF",
        "-DBUILD_TESTING=OFF",
        "-DENABLE_TEST=OFF",
        "-DENABLE_TAR=OFF",
        "-DENABLE_CPIO=OFF",
        "-DENABLE_CAT=OFF",
        "-DENABLE_UNZIP=OFF",
        "-DENABLE_WERROR=OFF",
        "-DENABLE_ZLIB=ON",
        "-DENABLE_LZMA=ON",
        f"-DLIBLZMA_INCLUDE_DIR={lzma_inc}",
        f"-DLIBLZMA_LIBRARY={lzma_lib}",
        "-DENABLE_BZip2=OFF",
        "-DENABLE_LIBB2=OFF",
        "-DENABLE_LZ4=OFF",
        "-DENABLE_LZO=OFF",
        "-DENABLE_ZSTD=OFF",
        "-DENABLE_OPENSSL=OFF",
        "-DENABLE_NETTLE=OFF",
        "-DENABLE_LIBXML2=OFF",
        "-DENABLE_EXPAT=OFF",
        "-DENABLE_PCREPOSIX=OFF",
        "-DENABLE_PCRE2POSIX=OFF",
        "-DENABLE_LIBGCC=OFF",
        "-DENABLE_ICONV=OFF",
        "-DENABLE_ACL=OFF",
        "-DENABLE_XATTR=OFF",
        "-DENABLE_MBEDTLS=OFF",
    ])
    run(["cmake", "--build", LA_BUILD, "--target", "archive_static", "-j", "5"])

    la_lib = os.path.join(LA_BUILD, "libarchive", "libarchive.a")
    la_inc = os.path.join(LA_SRC, "libarchive")
    if not os.path.isfile(la_lib):
        raise FileNotFoundError(f"libarchive.a not found at {la_lib}")

    # 3. Compile & Link libskyrecom_archive.so (16 KiB aligned, 0 TEXTREL)
    print("=== 3/3: Linking libskyrecom_archive.so ===", flush=True)
    run([
        CLANG,
        "--target=aarch64-linux-android28",
        "-shared", "-O2", "-fPIC",
        f"-I{la_inc}",
        JNI_SRC,
        la_lib,
        lzma_lib,
        "-lz", "-llog", "-lm", "-lc",
        "-Wl,-soname,libskyrecom_archive.so",
        "-Wl,-z,max-page-size=16384",
        "-Wl,--exclude-libs,libarchive.a",
        "-Wl,--exclude-libs,liblzma.a",
        "-Wl,--no-undefined",
        "-o", OUT_SO,
    ])
    verify_elf(OUT_SO)
    print("ARCHIVE_ANDROID_ARM64_OK")


if __name__ == "__main__":
    main()
