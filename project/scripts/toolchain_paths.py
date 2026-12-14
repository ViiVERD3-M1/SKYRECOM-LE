"""
Portable toolchain & workspace path resolution for SKYRECOM LE build/audit scripts.

Resolves workspace root, Android SDK/NDK/build-tools, JDK, and keystore dynamically
from environment variables and standard install locations — zero hardcoded host paths
or usernames.
"""
from __future__ import annotations

import os
import shutil
from pathlib import Path
from typing import Optional

WORKSPACE = str(Path(__file__).resolve().parents[2])


def find_android_sdk() -> str:
    for env_var in ("ANDROID_HOME", "ANDROID_SDK_ROOT"):
        val = os.environ.get(env_var, "").strip()
        if val and os.path.isdir(val):
            return val
    candidates = [
        Path.home() / "AppData" / "Local" / "Android" / "Sdk",
        Path.home() / "Android" / "Sdk",
        Path.home() / "Library" / "Android" / "sdk",
    ]
    for c in candidates:
        if c.is_dir():
            return str(c)
    return str(candidates[0])


def _ver_key(name: str) -> tuple:
    parts = []
    for p in name.replace("-", ".").split("."):
        try:
            parts.append((0, int(p)))
        except ValueError:
            parts.append((1, p))
    return tuple(parts)


def find_android_ndk(sdk: Optional[str] = None) -> str:
    for env_var in ("ANDROID_NDK_HOME", "ANDROID_NDK_ROOT", "NDK_HOME"):
        val = os.environ.get(env_var, "").strip()
        if val and os.path.isdir(val):
            return val
    sdk_dir = Path(sdk or find_android_sdk())
    ndk_root = sdk_dir / "ndk"
    if ndk_root.is_dir():
        versions = [d for d in ndk_root.iterdir() if d.is_dir()]
        if versions:
            versions.sort(key=lambda d: _ver_key(d.name), reverse=True)
            return str(versions[0])
    return str(ndk_root / "29.0.14206865")


def find_ndk_bin(sdk: Optional[str] = None) -> str:
    ndk = Path(find_android_ndk(sdk))
    host_tag = "windows-x86_64" if os.name == "nt" else "linux-x86_64"
    return str(ndk / "toolchains" / "llvm" / "prebuilt" / host_tag / "bin")


def find_build_tools(sdk: Optional[str] = None) -> str:
    sdk_dir = Path(sdk or find_android_sdk())
    bt_root = sdk_dir / "build-tools"
    if bt_root.is_dir():
        versions = [d for d in bt_root.iterdir() if d.is_dir()]
        if versions:
            versions.sort(key=lambda d: _ver_key(d.name), reverse=True)
            return str(versions[0])
    return str(bt_root / "36.0.0")


def find_android_jar(sdk: Optional[str] = None, preferred_api: int = 34) -> str:
    sdk_dir = Path(sdk or find_android_sdk())
    pref = sdk_dir / "platforms" / f"android-{preferred_api}" / "android.jar"
    if pref.is_file():
        return str(pref)
    plat_root = sdk_dir / "platforms"
    if plat_root.is_dir():
        jars = sorted(plat_root.glob("android-*/android.jar"), reverse=True)
        if jars:
            return str(jars[0])
    return str(pref)


def find_javac() -> str:
    java_home = os.environ.get("JAVA_HOME", "").strip()
    exe = "javac.exe" if os.name == "nt" else "javac"
    if java_home:
        cand = Path(java_home) / "bin" / exe
        if cand.is_file():
            return str(cand)
    which = shutil.which("javac")
    if which:
        return which
    if os.name == "nt":
        for root in (
            Path(r"C:\Program Files\Eclipse Adoptium"),
            Path(r"C:\Program Files\Java"),
            Path(r"C:\Program Files\Microsoft"),
        ):
            if root.is_dir():
                found = sorted(root.glob("jdk-*/bin/javac.exe"), reverse=True)
                if found:
                    return str(found[0])
    return exe


def find_host_clang() -> str:
    which = shutil.which("clang")
    if which:
        return which
    if os.name == "nt":
        cand = Path(r"C:\Program Files\LLVM\bin\clang.exe")
        if cand.is_file():
            return str(cand)
    return "clang"


SDK = find_android_sdk()
NDK_DIR = find_android_ndk(SDK)
NDK_BIN = find_ndk_bin(SDK)
BUILD_TOOLS = find_build_tools(SDK)
ANDROID_JAR = find_android_jar(SDK, 34)
JAVAC = find_javac()
KEYSTORE = str(Path.home() / ".android" / "debug.keystore")
_EXT = ".exe" if os.name == "nt" else ""
NDK_CLANG = os.path.join(NDK_BIN, f"clang{_EXT}")
NDK_CLANGXX = os.path.join(NDK_BIN, f"clang++{_EXT}")
NDK_STRIP = os.path.join(NDK_BIN, f"llvm-strip{_EXT}")
NDK_OBJCOPY = os.path.join(NDK_BIN, f"llvm-objcopy{_EXT}")
NDK_AR = os.path.join(NDK_BIN, f"llvm-ar{_EXT}")
NDK_NM = os.path.join(NDK_BIN, f"llvm-nm{_EXT}")
NDK_READELF = os.path.join(NDK_BIN, f"llvm-readelf{_EXT}")
NDK_LD = os.path.join(NDK_BIN, f"ld.lld{_EXT}")
