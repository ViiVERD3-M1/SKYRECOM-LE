#!/usr/bin/env python3
"""
SKYRECOM LE — First Android ARM64 Integration APK Builder (SLDX-07 / M08)

Packages:
  - libskyrecom_m08_host.so (JNI native host linking libTESV.so, 16 KiB aligned, 0 TEXTREL)
  - libTESV.so              (AOT guest functions + Win32/D3D9 runtime modules)
  - libmalvyr9_d3d9.so      (MALVYR 9 Native Vulkan 1.1 Renderer + MTE)
  - assets/licenses/*       (GNU GPL v3.0 + compatible OSS third-party licenses)
  - MainActivity.java       (Launcher + Settings + Load Order + Vulkan SurfaceView)
"""

import os
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path
from elftools.elf.elffile import ELFFile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toolchain_paths import (
    WORKSPACE, SDK, NDK_BIN, BUILD_TOOLS, ANDROID_JAR,
    JAVAC, KEYSTORE, NDK_CLANG, NDK_CLANGXX, NDK_STRIP,
)

_BAT = ".bat" if os.name == "nt" else ""
_EXE = ".exe" if os.name == "nt" else ""
AAPT2 = os.path.join(BUILD_TOOLS, f"aapt2{_EXE}")
D8 = os.path.join(BUILD_TOOLS, f"d8{_BAT}")
ZIPALIGN = os.path.join(BUILD_TOOLS, f"zipalign{_EXE}")
APKSIGNER = os.path.join(BUILD_TOOLS, f"apksigner{_BAT}")

ANDROID_DIR = os.path.join(WORKSPACE, "project", "android")
BUILD_DIR = os.path.join(ANDROID_DIR, "build")
STAGE_DIR = os.path.join(BUILD_DIR, "stage")
ABI_DIR = os.path.join(STAGE_DIR, "lib", "arm64-v8a")

RUNTIME_INC = os.path.join(WORKSPACE, "project", "runtime", "include")
SDL3_DIR = os.path.join(WORKSPACE, "project", "lab_userdata", "astra02_sdl3")
MALVYR9_DIR = os.path.join(WORKSPACE, "project", "third_party", "malvyr9_android_arm64")
ADRENOTOOLS_DIR = os.path.join(WORKSPACE, "project", "third_party", "libadrenotools")
ADRENOTOOLS_BUILD = os.path.join(ADRENOTOOLS_DIR, "build-arm64")
FAUDIO_LIB_DIR = os.path.join(WORKSPACE, "project", "third_party", "faudio_android_arm64", "lib", "arm64-v8a")
FAUDIO_SRC_DIR = os.path.join(WORKSPACE, "project", "third_party", "FAudio")
FFMPEG_SRC_DIR = os.path.join(WORKSPACE, "project", "third_party", "FFmpeg")
ARCHIVE_LIB_SO = os.path.join(WORKSPACE, "project", "third_party", "archive_android_arm64", "lib", "arm64-v8a", "libskyrecom_archive.so")
LIBARCHIVE_SRC_DIR = os.path.join(WORKSPACE, "project", "third_party", "libarchive")
XZ_SRC_DIR = os.path.join(WORKSPACE, "project", "third_party", "xz")
LIBTESV_SO = os.path.join(WORKSPACE, "project", "recomp", "link", "libTESV.so")
LIBBINK_AOT_SO = os.path.join(WORKSPACE, "project", "recomp", "link", "libskyrecom_bink_aot.so")
LIBSKSE_SO = os.path.join(WORKSPACE, "project", "recomp", "link", "libskyrecom_skse.so")
OUT_APK = os.path.join(BUILD_DIR, "skyrecom-le-exp-malvyr9-ab-m1.apk")


def run(cmd, cwd=None):
    print("+", " ".join(cmd))
    res = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if res.returncode != 0:
        if res.stdout:
            print(res.stdout)
        if res.stderr:
            print(res.stderr)
        sys.exit(res.returncode)
    return res


def verify_elf(so_path):
    with open(so_path, "rb") as f:
        elf = ELFFile(f)
        load_align_ok = all(s["p_align"] == 0x4000 for s in elf.iter_segments() if s["p_type"] == "PT_LOAD")
        has_textrel = False
        dyn = elf.get_section_by_name(".dynamic")
        if dyn:
            for t in dyn.iter_tags():
                if t.entry.d_tag in ("DT_TEXTREL",) or (t.entry.d_tag == "DT_FLAGS" and (t.entry.d_val & 0x4)):
                    has_textrel = True
    print(f"  ELF verify {os.path.basename(so_path)}: 16KiB_align={load_align_ok} textrel={has_textrel}")
    if not load_align_ok or has_textrel:
        sys.exit(1)


def main():
    # Clean only intermediate build dirs so previous APKs in BUILD_DIR are preserved!
    for sub in ("stage", "obj", "gen", "classes", "dex"):
        p = os.path.join(BUILD_DIR, sub)
        if os.path.isdir(p):
            shutil.rmtree(p)
    os.makedirs(ABI_DIR, exist_ok=True)
    os.makedirs(os.path.join(BUILD_DIR, "obj"), exist_ok=True)
    os.makedirs(os.path.join(BUILD_DIR, "gen"), exist_ok=True)
    os.makedirs(os.path.join(BUILD_DIR, "classes"), exist_ok=True)
    os.makedirs(os.path.join(BUILD_DIR, "dex"), exist_ok=True)

    # 1. Build libskyrecom_m08_host.so linked against libTESV.so, libSDL3.so, and libadrenotools
    host_obj = os.path.join(BUILD_DIR, "obj", "skyrecom_android_host.o")
    host_so = os.path.join(ABI_DIR, "libskyrecom_m08_host.so")
    jni_c = os.path.join(ANDROID_DIR, "jni", "skyrecom_android_host.c")
    sdl3_so = os.path.join(SDL3_DIR, "lib", "arm64-v8a", "libSDL3.so")
    adrenotools_a = os.path.join(ADRENOTOOLS_BUILD, "libadrenotools.a")
    linkerns_a = os.path.join(ADRENOTOOLS_BUILD, "lib", "linkernsbypass", "liblinkernsbypass.a")
    home_dir = str(Path.home())
    run([
        NDK_CLANG,
        "--target=aarch64-linux-android28",
        "-c", "-O2", "-fPIC",
        f"-ffile-prefix-map={WORKSPACE}=.",
        f"-ffile-prefix-map={home_dir}=.",
        f"-fmacro-prefix-map={WORKSPACE}=.",
        f"-fmacro-prefix-map={home_dir}=.",
        f"-I{RUNTIME_INC}",
        f"-I{os.path.join(SDL3_DIR, 'include')}",
        f"-I{os.path.join(ADRENOTOOLS_DIR, 'include')}",
        jni_c,
        "-o", host_obj,
    ])
    run([
        NDK_CLANGXX,
        "--target=aarch64-linux-android28",
        "-shared", "-O2", "-fPIC",
        host_obj,
        adrenotools_a,
        linkerns_a,
        f"-L{os.path.dirname(LIBTESV_SO)}", "-lTESV",
        f"-L{os.path.dirname(sdl3_so)}", "-lSDL3",
        "-Wl,-soname,libskyrecom_m08_host.so",
        "-Wl,-rpath,$ORIGIN",
        "-Wl,-z,max-page-size=16384",
        "-Wl,--exclude-libs,libadrenotools.a",
        "-Wl,--exclude-libs,liblinkernsbypass.a",
        "-Wl,--no-undefined",
        "-landroid", "-llog", "-ldl", "-lm", "-lc",
        "-o", host_so,
    ])
    verify_elf(host_so)

    # Stage libadrenotools hook shared libraries into lib/arm64-v8a/ (16 KiB aligned, 0 TEXTREL)
    hook_dir = os.path.join(ADRENOTOOLS_BUILD, "src", "hook")
    for hook_so in ("libhook_impl.so", "libmain_hook.so", "libfile_redirect_hook.so", "libgsl_alloc_hook.so"):
        dst_h = os.path.join(ABI_DIR, hook_so)
        shutil.copy2(os.path.join(hook_dir, hook_so), dst_h)
        verify_elf(dst_h)

    # 2. Stage canonical ARM64 shared libraries (MALVYR 9 + MTE native — zero DXVK / LeeGao BCn)
    ndk_libcxx = os.path.join(NDK_BIN, "..", "sysroot", "usr", "lib", "aarch64-linux-android", "libc++_shared.so")
    shutil.copy2(ndk_libcxx, os.path.join(ABI_DIR, "libc++_shared.so"))
    shutil.copy2(sdl3_so, os.path.join(ABI_DIR, "libSDL3.so"))
    for audio_lib in ("libavutil.so", "libavcodec.so", "libFAudio.so"):
        dst_a = os.path.join(ABI_DIR, audio_lib)
        shutil.copy2(os.path.join(FAUDIO_LIB_DIR, audio_lib), dst_a)
        verify_elf(dst_a)
    malvyr9_src = os.path.join(MALVYR9_DIR, "lib", "arm64-v8a", "libmalvyr9_d3d9.so")
    if os.path.isfile(malvyr9_src):
        shutil.copy2(malvyr9_src, os.path.join(ABI_DIR, "libmalvyr9_d3d9.so"))
    else:
        print(f"ERROR: Missing required MALVYR 9 backend {malvyr9_src}!")
        sys.exit(1)
    shutil.copy2(LIBTESV_SO, os.path.join(ABI_DIR, "libTESV.so"))
    if os.path.isfile(LIBBINK_AOT_SO):
        dst_bink = os.path.join(ABI_DIR, "libskyrecom_bink_aot.so")
        shutil.copy2(LIBBINK_AOT_SO, dst_bink)
        verify_elf(dst_bink)
    # Clean-room GPLv3 policy: NEVER bundle cloned SKSE/plugin libraries (libskyrecom_skse.so).
    # Users supply their own official skse_1_9_32.dll + Data/Scripts/*.pex + Plugins/*.dll,
    # executed natively via our GPLv3 PE32 Loader + SKYRECOM-PE32-VM (Zydis MIT) inside libTESV.so.
    if os.path.isfile(ARCHIVE_LIB_SO):
        dst_arch = os.path.join(ABI_DIR, "libskyrecom_archive.so")
        shutil.copy2(ARCHIVE_LIB_SO, dst_arch)
        verify_elf(dst_arch)
    else:
        print(f"ERROR: Missing required {ARCHIVE_LIB_SO}! Run build_archive_android.py first.")
        sys.exit(1)
    # Onda 1: Strip debug/symtab sections FIRST from staged APK .so copies (removes DWARF host paths cleanly,
    # preserves .dynsym & 16 KiB PT_LOAD) BEFORE privacy scrubbing so runtime .rodata strings are never touched!
    if os.path.isfile(NDK_STRIP):
        saved_bytes = 0
        for fn in sorted(os.listdir(ABI_DIR)):
            if not fn.endswith(".so"):
                continue
            so_path = os.path.join(ABI_DIR, fn)
            before = os.path.getsize(so_path)
            subprocess.run([NDK_STRIP, "--strip-unneeded", so_path], check=True)
            after = os.path.getsize(so_path)
            saved_bytes += max(0, before - after)
            verify_elf(so_path)
        print(f"  Onda 1 strip-unneeded saved {saved_bytes / 1e6:.2f} MB across staged .so libraries")
    else:
        verify_elf(os.path.join(ABI_DIR, "libSDL3.so"))
        verify_elf(os.path.join(ABI_DIR, "libmalvyr9_d3d9.so"))
        verify_elf(os.path.join(ABI_DIR, "libTESV.so"))

    # Privacy hygiene: scrub ONLY real build-host paths (e.g. D:/SKYRECOM LE..., D:/MALVYR..., /c/Users/...)
    # from stripped .so copies. NEVER touch virtual Win32 guest VFS paths like C:\SKYRECOM\Documents!
    def scrub_staged_so(so_path):
        data = bytearray(open(so_path, "rb").read())
        changed = False
        # 1. Replace host workspace DT_RUNPATH / assert paths (e.g. D:/SKYRECOM LE... or D:/MALVYR...) with "$ORIGIN" + NUL padding
        for m in re.finditer(rb'[A-Za-z]:[/\\](?:SKYRECOM\s+LE|MALVYR)[^\x00]+', data):
            orig_len = m.end() - m.start()
            if orig_len >= 7:
                repl = b"$ORIGIN" + b"\x00" * (orig_len - 7)
                data[m.start():m.end()] = repl
                changed = True
        # 2. Replace any MSYS/Windows host user paths with neutral tag
        for pat in (rb'/[a-zA-Z]/Users/[^ \x00"\']+', rb'[A-Za-z]:[/\\]Users[/\\][^ \x00"\']+'):
            for m in re.finditer(pat, data):
                orig_len = m.end() - m.start()
                tag = b"/android-ndk"
                repl = tag + (b" " * (orig_len - len(tag))) if orig_len >= len(tag) else (b" " * orig_len)
                data[m.start():m.end()] = repl
                changed = True
        if changed:
            with open(so_path, "wb") as f:
                f.write(data)
            print(f"  Privacy scrub applied to staged {os.path.basename(so_path)}")

    for fn in sorted(os.listdir(ABI_DIR)):
        if fn.endswith(".so"):
            scrub_staged_so(os.path.join(ABI_DIR, fn))

    lic_dst = os.path.join(STAGE_DIR, "assets", "licenses")
    os.makedirs(lic_dst, exist_ok=True)
    app_lic_src = os.path.join(ANDROID_DIR, "assets", "licenses")
    if os.path.isdir(app_lic_src):
        shutil.copytree(app_lic_src, lic_dst, dirs_exist_ok=True)
    if os.path.isfile(os.path.join(FAUDIO_SRC_DIR, "LICENSE")):
        shutil.copy2(os.path.join(FAUDIO_SRC_DIR, "LICENSE"), os.path.join(lic_dst, "FAudio-ZLIB.txt"))
    if os.path.isfile(os.path.join(FFMPEG_SRC_DIR, "COPYING.LGPLv2.1")):
        shutil.copy2(os.path.join(FFMPEG_SRC_DIR, "COPYING.LGPLv2.1"), os.path.join(lic_dst, "FFmpeg-LGPL-2.1.txt"))
    if os.path.isfile(os.path.join(LIBARCHIVE_SRC_DIR, "COPYING")):
        shutil.copy2(os.path.join(LIBARCHIVE_SRC_DIR, "COPYING"), os.path.join(lic_dst, "libarchive-BSD2.txt"))
    if os.path.isfile(os.path.join(XZ_SRC_DIR, "COPYING.0BSD")):
        shutil.copy2(os.path.join(XZ_SRC_DIR, "COPYING.0BSD"), os.path.join(lic_dst, "liblzma-0BSD.txt"))
    if os.path.isfile(os.path.join(ADRENOTOOLS_DIR, "LICENSE")):
        shutil.copy2(os.path.join(ADRENOTOOLS_DIR, "LICENSE"), os.path.join(lic_dst, "libadrenotools-BSD2.txt"))
    if os.path.isfile(os.path.join(SDL3_DIR, "LICENSE.txt")):
        shutil.copy2(os.path.join(SDL3_DIR, "LICENSE.txt"), os.path.join(lic_dst, "SDL3-ZLIB.txt"))
    pcrecomp_lic = os.path.join(WORKSPACE, "tools", "pcrecomp", "LICENSE")
    if os.path.isfile(pcrecomp_lic):
        shutil.copy2(pcrecomp_lic, os.path.join(lic_dst, "PCRecomp-MIT.txt"))
    gpl_src = os.path.join(WORKSPACE, "LICENSE")
    if os.path.isfile(gpl_src):
        shutil.copy2(gpl_src, os.path.join(lic_dst, "SKYRECOM-LE-GPLv3.txt"))
    # Write clean public integration notice (GPLv3 + MALVYR 9 + MTE native)
    with open(os.path.join(STAGE_DIR, "assets", "MALVYR9-INTEGRATION-NOTICE.md"), "w", encoding="utf-8") as fn_out:
        fn_out.write(
            "# SKYRECOM LE — License & Third-Party Integration Notice\n\n"
            "SKYRECOM LE, MALVYR 9, and MALVYR Texture Engine (MTE) original source code are\n"
            "licensed under the **GNU General Public License v3.0 (GPLv3)**.\n\n"
            "No copyrighted game files, executables, or Bethesda Game Studios assets are included.\n"
            "Users must supply their own legally owned copy of Skyrim Legendary Edition (1.9.32.0).\n\n"
            "This application packages clean-room Android ARM64 builds of:\n"
            "- MALVYR 9 Native Vulkan 1.1 Renderer + MALVYR Texture Engine (MTE) (GPLv3)\n"
            "- Epimetheus / Pandora Behaviour Engine+ (GPLv3) + serde-hkx (MIT / Apache-2.0)\n"
            "- SKYRECOM-PE32-VM x86-32 DLL Execution Engine (GPLv3) + Zydis v4.1.0 Decoder (MIT)\n"
            "- astc-encoder (Apache-2.0), volk (MIT), shaderc / SPIRV-Tools / Vulkan-Headers (Apache-2.0/BSD/MIT)\n"
            "- PCRecomp toolchain runtime headers (MIT)\n"
            "- SDL3 (zlib), FAudio (zlib), FFmpeg shared libraries (LGPL-2.1+, CONFIG_GPL=0)\n"
            "- libarchive (BSD-2-Clause), XZ/liblzma (0BSD), zlib (zlib), libadrenotools/linkernsbypass (BSD-2-Clause)\n"
            "- Android NDK libc++_shared (Apache-2.0 WITH LLVM-exception)\n\n"
            "Full license texts are preserved under `assets/licenses/`.\n"
        )

    ui_assets_src = os.path.join(ANDROID_DIR, "assets", "ui")
    if os.path.isdir(ui_assets_src):
        shutil.copytree(ui_assets_src, os.path.join(STAGE_DIR, "assets", "ui"), dirs_exist_ok=True)
    m9_seed_src = os.path.join(ANDROID_DIR, "assets", "malvyr9_prewarm_seed.bin")
    if os.path.isfile(m9_seed_src):
        shutil.copy2(m9_seed_src, os.path.join(STAGE_DIR, "assets", "malvyr9_prewarm_seed.bin"))

    # 3. Compile resources & manifest with aapt2
    res_zip = os.path.join(BUILD_DIR, "res.zip")
    base_apk = os.path.join(BUILD_DIR, "base_unaligned.apk")
    run([AAPT2, "compile", "--dir", os.path.join(ANDROID_DIR, "res"), "-o", res_zip])
    run([
        AAPT2, "link",
        "-I", ANDROID_JAR,
        "--manifest", os.path.join(ANDROID_DIR, "AndroidManifest.xml"),
        "--java", os.path.join(BUILD_DIR, "gen"),
        "-A", os.path.join(STAGE_DIR, "assets"),
        "-o", base_apk,
        res_zip,
    ])

    # 4. Compile Java & build classes.dex with d8
    r_java = os.path.join(BUILD_DIR, "gen", "com", "skyrecom", "le", "exp", "R.java")
    java_dir = os.path.join(ANDROID_DIR, "java", "com", "skyrecom", "le")
    sdl3_jar = os.path.join(SDL3_DIR, "java", "classes.jar")
    java_srcs = [
        os.path.join(java_dir, "MainActivity.java"),
        os.path.join(java_dir, "SkyrimSDLActivity.java"),
        os.path.join(java_dir, "VirtualGamepadView.java"),
        os.path.join(java_dir, "ControlCustomizerDialog.java"),
        os.path.join(java_dir, "LauncherTheme.java"),
        os.path.join(java_dir, "LauncherI18n.java"),
        os.path.join(java_dir, "ArchiveExtractor.java"),
        os.path.join(java_dir, "FomodParser.java"),
        os.path.join(java_dir, "ModManager.java"),
        os.path.join(java_dir, "ModListPackager.java"),
        os.path.join(java_dir, "SkseArchiveInstaller.java"),
        os.path.join(java_dir, "FomodWizardDialog.java"),
        os.path.join(java_dir, "GameImage.java"),
        os.path.join(java_dir, "EssSaveParser.java"),
        os.path.join(java_dir, "DeviceTelemetryMonitor.java"),
        os.path.join(java_dir, "GpuDriverManager.java"),
        os.path.join(java_dir, "GpuPresetDetector.java"),
        os.path.join(java_dir, "PhysicalGamepadMapper.java"),
        os.path.join(java_dir, "PhysicalControllerManager.java"),
        os.path.join(java_dir, "SkyuiPsIconsPatcher.java"),
        os.path.join(java_dir, "ButtonIconAssetInjector.java"),
        os.path.join(java_dir, "LargeFontAssetPatcher.java"),
        os.path.join(java_dir, "InGameSettingsDrawer.java"),
        os.path.join(java_dir, "KhaosMobileUiAdapter.java"),
        os.path.join(java_dir, "BehaviorEngineManager.java"),
    ]
    if os.path.isfile(r_java):
        java_srcs.append(r_java)
    run([
        JAVAC, "-encoding", "UTF-8", "-source", "11", "-target", "11",
        "-classpath", f"{ANDROID_JAR}{os.pathsep}{sdl3_jar}",
        "-d", os.path.join(BUILD_DIR, "classes"),
        *java_srcs,
    ])

    classes_dir = os.path.join(BUILD_DIR, "classes")
    app_classes_jar = os.path.join(BUILD_DIR, "app_classes.jar")
    with zipfile.ZipFile(app_classes_jar, "w", compression=zipfile.ZIP_STORED) as zf:
        for root_d, _, files in os.walk(classes_dir):
            for fn in files:
                if fn.endswith(".class"):
                    full_p = os.path.join(root_d, fn)
                    rel_p = os.path.relpath(full_p, classes_dir).replace("\\", "/")
                    zf.write(full_p, rel_p)
    run([
        D8, "--min-api", "28", "--lib", ANDROID_JAR,
        "--output", os.path.join(BUILD_DIR, "dex"),
        app_classes_jar, sdl3_jar,
    ])

    # 5. Merge classes.dex and lib/arm64-v8a/*.so using universal DEFLATE level 9.
    # Safe on ALL Android devices (API 28..36, 4 KiB & 16 KiB page-size kernels) because
    # AndroidManifest.xml sets android:extractNativeLibs="true" and every .so has native 16 KiB PT_LOAD alignment.
    with zipfile.ZipFile(base_apk, "a", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        zf.write(os.path.join(BUILD_DIR, "dex", "classes.dex"), "classes.dex", compress_type=zipfile.ZIP_DEFLATED)
        for fn in sorted(os.listdir(ABI_DIR)):
            zf.write(os.path.join(ABI_DIR, fn), f"lib/arm64-v8a/{fn}", compress_type=zipfile.ZIP_DEFLATED)

    aligned_apk = os.path.join(BUILD_DIR, "base_aligned.apk")
    run([ZIPALIGN, "-f", "-P", "16", "4", base_apk, aligned_apk])
    run([
        APKSIGNER, "sign",
        "--v1-signing-enabled", "true",
        "--v2-signing-enabled", "true",
        "--v3-signing-enabled", "true",
        "--ks", KEYSTORE,
        "--ks-pass", "pass:android",
        "--key-pass", "pass:android",
        "--out", OUT_APK,
        aligned_apk,
    ])
    run([APKSIGNER, "verify", "--verbose", OUT_APK])
    # Clean-room SKSE, License & Privacy audit: ZERO game assets AND ZERO host/personal strings!
    host_user = os.path.basename(os.path.expanduser("~")).encode("utf-8", errors="ignore")
    privacy_pats = [
        ("win_users",   re.compile(rb"(?i)[a-z]:[/\\]users[/\\]")),
        ("msys_users",  re.compile(rb"(?i)/[a-z]/users/")),
        ("host_drive",  re.compile(rb"(?i)[a-z]:[/\\](?:skyrecom\s+le|malvyr)")),
    ]
    if len(host_user) >= 3:
        privacy_pats.insert(0, ("host_user", re.compile(rb"(?i)" + re.escape(host_user))))
    privacy_hits = []
    with zipfile.ZipFile(OUT_APK, "r") as zf:
        names = zf.namelist()
        bad_scripts = [n for n in names if n.lower().endswith((".pex", ".psc", ".bsa", ".esm", ".esp"))]
        has_gpl_lic = "assets/licenses/SKYRECOM-LE-GPLv3.txt" in names
        has_zyd_lic = "assets/licenses/Zydis-MIT.txt" in names
        has_m9_so   = "lib/arm64-v8a/libmalvyr9_d3d9.so" in names
        has_skse_clone = "lib/arm64-v8a/libskyrecom_skse.so" in names
        has_arch_so = "lib/arm64-v8a/libskyrecom_archive.so" in names
        has_ui_logo = "assets/ui/logo_skyrecom_le.png" in names
        for n in names:
            blob = zf.read(n)
            for label, pat in privacy_pats:
                if pat.search(blob):
                    privacy_hits.append(f"{n}:{label}")
        print(f"  APK audit: malvyr9={has_m9_so} skse_clone={has_skse_clone} zydis_mit={has_zyd_lic} archive={has_arch_so} ui_pack={has_ui_logo} gplv3={has_gpl_lic} | forbidden_assets={len(bad_scripts)} | privacy_leaks={len(privacy_hits)}")
        if not has_m9_so or has_skse_clone or not has_zyd_lic or not has_arch_so or not has_ui_logo or not has_gpl_lic or bad_scripts or privacy_hits:
            print("ERROR: APK clean-room/privacy/license audit failed:", bad_scripts, privacy_hits)
            sys.exit(1)
    print(f"\nSUCCESS: {OUT_APK} ({os.path.getsize(OUT_APK):,} bytes)")


if __name__ == "__main__":
    main()
