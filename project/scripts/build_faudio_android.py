#!/usr/bin/env python3
"""
SKYRECOM LE — Build libFAudio.so (FAudio + F3DAudio + FAudioFX Reverb + Native AAudio + LGPL WMAv2)
for Android ARM64 (API 28+, 16 KiB aligned, zero TEXTREL).
"""

import os
import shutil
import subprocess
import sys
from elftools.elf.elffile import ELFFile

from pathlib import Path
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toolchain_paths import WORKSPACE, NDK_CLANG as CLANG
HOME_DIR = str(Path.home())
FAUDIO_DIR = os.path.join(WORKSPACE, "project", "third_party", "FAudio")
FFMPEG_DIR = os.path.join(WORKSPACE, "project", "third_party", "ffmpeg_android_arm64")
SDL3_DIR   = os.path.join(WORKSPACE, "project", "lab_userdata", "astra02_sdl3")
OUT_DIR    = os.path.join(WORKSPACE, "project", "third_party", "faudio_android_arm64", "lib", "arm64-v8a")
WMADEC_SRC = os.path.join(WORKSPACE, "project", "runtime", "src", "faudio_ffmpeg_wmadec.c")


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
    os.makedirs(OUT_DIR, exist_ok=True)
    faudio_srcs = [
        "F3DAudio.c", "FACT3D.c", "FACT.c", "FACT_internal.c",
        "FAPOBase.c", "FAPOFX.c", "FAPOFX_echo.c", "FAPOFX_eq.c",
        "FAPOFX_masteringlimiter.c", "FAPOFX_reverb.c",
        "FAudio.c", "FAudioFX_reverb.c", "FAudioFX_collector.c", "FAudioFX_volumemeter.c",
        "FAudio_internal.c", "FAudio_internal_simd.c", "FAudio_operationset.c",
        "FAudio_platform_aaudio.c",
    ]
    srcs = [os.path.join(FAUDIO_DIR, "src", s) for s in faudio_srcs] + [WMADEC_SRC]
    out_so = os.path.join(OUT_DIR, "libFAudio.so")

    cmd = [
        CLANG,
        "--target=aarch64-linux-android28",
        "-march=armv8-a",
        "-mtune=generic",
        "-mno-outline-atomics",
        "-fno-math-errno",
        "-shared", "-O3", "-fPIC", "-std=c99",
        "-DNDEBUG",
        f"-ffile-prefix-map={WORKSPACE}=.",
        f"-ffile-prefix-map={HOME_DIR}=.",
        f"-fmacro-prefix-map={WORKSPACE}=.",
        f"-fmacro-prefix-map={HOME_DIR}=.",
        "-DFAUDIO_AAUDIO_PLATFORM",
        "-DHAVE_WMADEC",
        "-DDISABLE_XNASONG",
        "-DFAUDIO_DISABLE_DEBUGCONFIGURATION",
        f"-I{os.path.join(FAUDIO_DIR, 'include')}",
        f"-I{os.path.join(FAUDIO_DIR, 'src')}",
        f"-I{os.path.join(FFMPEG_DIR, 'include')}",
        *srcs,
        f"-L{os.path.join(FFMPEG_DIR, 'lib')}", "-lavcodec", "-lavutil",
        "-Wl,-soname,libFAudio.so",
        "-Wl,-rpath,$ORIGIN",
        "-Wl,-z,max-page-size=16384",
        "-Wl,--no-undefined",
        "-laaudio", "-lm", "-llog", "-lc",
        "-o", out_so,
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        print("BUILD FAILED:\n", res.stderr)
        sys.exit(1)
    if res.stderr.strip():
        print("WARNINGS:\n", res.stderr.strip()[:2000])

    # Copy LGPL-2.1 FFmpeg .so alongside libFAudio.so for unified staging
    for lib_name in ("libavutil.so", "libavcodec.so"):
        src_lib = os.path.join(FFMPEG_DIR, "lib", lib_name)
        dst_lib = os.path.join(OUT_DIR, lib_name)
        shutil.copy2(src_lib, dst_lib)
        verify_elf(dst_lib)

    verify_elf(out_so)
    print("FAUDIO_ANDROID_ARM64_OK")


if __name__ == "__main__":
    main()
