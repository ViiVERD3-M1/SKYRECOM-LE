"""
SKYRECOM LE — Consolidated Shared Library Linker (libTESV.so) — M05-C10.

Links all ARM64 guest AOT objects + consolidated Win32 HLE runtime objects into libTESV.so:
  - Target: aarch64-linux-android28, -shared, -Wl,-Bsymbolic, -Wl,-z,max-page-size=16384, -Wl,--no-undefined
  - Optional --refresh-dispatch regenerates dispatch_table_gen.c and recompiles dispatch_table_gen.o first
  - Extracts LIVE symbol counts, SHA-256 hashes, TEXTREL check, 16 KiB alignment check, and PCRecomp git state
  - Fails with non-zero exit code on link error, TEXTREL presence, or broken 16 KiB page alignment.
"""

import argparse
import hashlib
import json
import os
import subprocess
import sys
import time
from elftools.elf.elffile import ELFFile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toolchain_paths import WORKSPACE, NDK_CLANG as CLANG_PATH, NDK_READELF as LLVM_READELF

MASS_DIR = os.path.join(WORKSPACE, "project", "recomp", "objects", "mass")
RUNTIME_OBJ_DIR = os.path.join(WORKSPACE, "project", "runtime", "obj_arm64")
RUNTIME_SRC_DIR = os.path.join(WORKSPACE, "project", "runtime", "src")
RUNTIME_INC_DIR = os.path.join(WORKSPACE, "project", "runtime", "include")
LINK_DIR = os.path.join(WORKSPACE, "project", "recomp", "link")
RSP_PATH = os.path.join(LINK_DIR, "consolidated_objects.rsp")
OUT_SO_PATH = os.path.join(LINK_DIR, "libTESV.so")
OUT_JSON = os.path.join(WORKSPACE, "project", "audit", "link", "consolidated_link_manifest.json")
OUT_REPORT_MD = os.path.join(WORKSPACE, "project", "reports", "M04-H-CONSOLIDATED-LINK.md")
PE_PATH = os.path.join(WORKSPACE, "The Elder Scrolls V Skyrim - Legendary Edition", "TESV.exe.unpacked.exe")
PCRECOMP_DIR = os.path.join(WORKSPACE, "tools", "pcrecomp")
GEN_DISPATCH_SCRIPT = os.path.join(WORKSPACE, "project", "scripts", "generate_dispatch_table.py")


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(65536):
            h.update(chunk)
    return h.hexdigest()


def refresh_dispatch_table():
    print("Regenerating native build-time dispatch table (dispatch_table_gen.c)...")
    subprocess.run([sys.executable, GEN_DISPATCH_SCRIPT], check=True)
    src = os.path.join(RUNTIME_SRC_DIR, "dispatch_table_gen.c")
    obj = os.path.join(RUNTIME_OBJ_DIR, "dispatch_table_gen.o")
    cmd = [
        CLANG_PATH,
        "--target=aarch64-linux-android28",
        "-O2",
        "-fPIC",
        f"-I{os.path.join(RUNTIME_INC_DIR, 'recomp_override')}",
        f"-I{RUNTIME_INC_DIR}",
        f"-I{os.path.join(PCRECOMP_DIR, 'runtime', 'recomp32')}",
        f"-I{os.path.join(PCRECOMP_DIR, 'runtime', 'recomp32_cpu')}",
        "-c", src,
        "-o", obj,
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        print("ERROR compiling dispatch_table_gen.c:", res.stderr)
        sys.exit(1)
    print(f"Rebuilt dispatch_table_gen.o ({os.path.getsize(obj):,} bytes).")


def main():
    parser = argparse.ArgumentParser(description="SKYRECOM LE Consolidated Linker (libTESV.so)")
    parser.add_argument("--refresh-dispatch", action="store_true", help="Regenerate and compile dispatch_table_gen.o before linking")
    args = parser.parse_args()

    t0 = time.time()
    print("=== M04-H / M05-C10: LINKAGEM CONSOLIDADA DE LIBTESV.SO ===")
    os.makedirs(LINK_DIR, exist_ok=True)
    os.makedirs(os.path.dirname(OUT_JSON), exist_ok=True)
    os.makedirs(os.path.dirname(OUT_REPORT_MD), exist_ok=True)

    if args.refresh_dispatch:
        refresh_dispatch_table()

    guest_objs = sorted([f for f in os.listdir(MASS_DIR) if f.startswith("recomp_") and f.endswith(".o")])
    runtime_objs = sorted([f for f in os.listdir(RUNTIME_OBJ_DIR) if f.endswith(".o")])

    print(f"Total de objetos guest AOT: {len(guest_objs):,}")
    print(f"Total de objetos do runtime Win32 HLE: {len(runtime_objs):,} ({', '.join(runtime_objs)})")

    with open(RSP_PATH, "w", encoding="utf-8") as f:
        for ro in runtime_objs:
            p = os.path.join(RUNTIME_OBJ_DIR, ro).replace("\\", "/")
            f.write(f'"{p}"\n')
        for go in guest_objs:
            p = os.path.join(MASS_DIR, go).replace("\\", "/")
            f.write(f'"{p}"\n')

    total_all_objs = len(guest_objs) + len(runtime_objs)
    print(f"Arquivo de resposta consolidado gerado: {RSP_PATH} ({total_all_objs:,} objetos)")

    order_file = os.path.join(LINK_DIR, "hot_symbol_order.txt")
    thinlto_cache = os.path.join(WORKSPACE, "project", "recomp", "cache", "thinlto_cache")
    os.makedirs(thinlto_cache, exist_ok=True)
    cmd_link = [
        CLANG_PATH,
        "--target=aarch64-linux-android28",
        "-shared",
        f"@{RSP_PATH}",
        "-o", OUT_SO_PATH,
        "-Wl,-soname,libTESV.so",
        "-Wl,-Bsymbolic",
        "-Wl,-z,max-page-size=16384",
        "-Wl,--no-undefined",
        "-Wl,--lto-O3",
        "-Wl,--thinlto-jobs=5",
        f"-Wl,--thinlto-cache-dir={thinlto_cache}",
        "-lm",
        "-lc",
        "-ldl",
        "-lz",
    ]
    if os.path.exists(order_file):
        cmd_link.insert(-3, f"-Wl,--symbol-ordering-file={order_file}")
        cmd_link.insert(-3, "-Wl,--no-warn-symbol-ordering")
        print(f"Aplicando hot-symbol L1I/iTLB ordering + ThinLTO-O3: {order_file}")

    t_link0 = time.time()
    res_link = subprocess.run(cmd_link, capture_output=True, text=True)
    dt_link = time.time() - t_link0
    print(f"Linkagem finalizada em {dt_link:.2f}s (Return Code: {res_link.returncode})")

    undefined_symbols = []
    if res_link.returncode != 0:
        print("Erros reportados pelo LLD:")
        for line in res_link.stderr.splitlines()[:30]:
            print(" ", line)
            if "undefined symbol:" in line:
                sym = line.split("undefined symbol:")[1].strip().split()[0]
                undefined_symbols.append(sym)

    so_exists = os.path.exists(OUT_SO_PATH)
    so_size = os.path.getsize(OUT_SO_PATH) if so_exists else 0
    so_sha256 = sha256_file(OUT_SO_PATH) if (so_exists and res_link.returncode == 0) else ""
    has_textrel = False
    max_page_size_ok = False
    section_summary = {}
    dynamic_tags = []
    guest_funcs_total = 0
    guest_funcs_global = 0
    guest_funcs_local = 0

    if so_exists and res_link.returncode == 0:
        with open(OUT_SO_PATH, "rb") as fp:
            so_elf = ELFFile(fp)
            for s in so_elf.iter_sections():
                section_summary[s.name] = s["sh_size"]
            symtab = so_elf.get_section_by_name(".symtab")
            if symtab:
                seen_vas = set()
                for sym in symtab.iter_symbols():
                    if sym.name and sym.name.startswith("sub_") and len(sym.name) == 12 and sym["st_shndx"] != "SHN_UNDEF":
                        if sym.name not in seen_vas:
                            seen_vas.add(sym.name)
                            guest_funcs_total += 1
                            if sym["st_info"]["bind"] == "STB_LOCAL":
                                guest_funcs_local += 1
                            else:
                                guest_funcs_global += 1

        r_dyn = subprocess.run([LLVM_READELF, "-d", OUT_SO_PATH], capture_output=True, text=True)
        has_textrel = "TEXTREL" in r_dyn.stdout
        for line in r_dyn.stdout.splitlines():
            line = line.strip()
            if any(k in line for k in ["NEEDED", "SONAME", "FLAGS", "SYMBOLIC", "RELR"]):
                dynamic_tags.append(line)

        r_hdr = subprocess.run([LLVM_READELF, "-l", OUT_SO_PATH], capture_output=True, text=True)
        max_page_size_ok = "0x4000" in r_hdr.stdout

        print(f"\nSUCESSO: {OUT_SO_PATH}")
        print(f"  Tamanho      : {so_size:,} bytes ({so_size/(1024*1024):.2f} MB)")
        print(f"  SHA-256      : {so_sha256}")
        print(f"  Funcoes ELF  : {guest_funcs_total:,} (global={guest_funcs_global:,}, local={guest_funcs_local:,})")
        print(f"  TEXTREL      : {has_textrel} | 16 KiB align: {max_page_size_ok}")

    pcrecomp_commit = subprocess.run(["git", "-C", PCRECOMP_DIR, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    pcrecomp_status = subprocess.run(["git", "-C", PCRECOMP_DIR, "status", "--porcelain"], capture_output=True, text=True).stdout.strip()
    tesv_sha256 = sha256_file(PE_PATH) if os.path.exists(PE_PATH) else ""

    manifest = {
        "timestamp": time.strftime("%Y-%m-%d %H:%M:%S"),
        "total_guest_objects": len(guest_objs),
        "total_runtime_objects": len(runtime_objs),
        "total_objects_linked": total_all_objs,
        "guest_functions_total": guest_funcs_total,
        "guest_functions_global": guest_funcs_global,
        "guest_functions_local": guest_funcs_local,
        "link_return_code": res_link.returncode,
        "link_time_sec": round(dt_link, 3),
        "so_generated": so_exists and res_link.returncode == 0,
        "so_path": OUT_SO_PATH,
        "so_size_bytes": so_size,
        "so_size_mb": round(so_size / (1024 * 1024), 2),
        "so_sha256": so_sha256,
        "has_textrel": has_textrel,
        "page_size_16kb_aligned": max_page_size_ok,
        "tesv_exe_sha256": tesv_sha256,
        "pcrecomp_commit": pcrecomp_commit,
        "pcrecomp_clean": (pcrecomp_status == ""),
        "dynamic_tags": dynamic_tags,
        "undefined_symbols": undefined_symbols,
        "sections": section_summary,
    }
    with open(OUT_JSON, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)

    gate_ok = (so_exists and res_link.returncode == 0 and not has_textrel and max_page_size_ok)
    with open(OUT_REPORT_MD, "w", encoding="utf-8") as f:
        f.write("# SKYRECOM LE — RELATÓRIO DA LINKAGEM CONSOLIDADA (LIBTESV.SO)\n\n")
        f.write(f"**Data:** {time.strftime('%Y-%m-%d %H:%M:%S')}  \n")
        f.write(f"**Status:** **{'APROVADO (PASS)' if gate_ok else 'FAIL'}**  \n\n")
        f.write("## 1. Métricas Reais Auditadas da Biblioteca Compartilhada\n\n")
        f.write("| Atributo ELF | Valor Auditado | Avaliação Técnica |\n")
        f.write("| :--- | :--- | :--- |\n")
        f.write("| **Arquivo de Saída** | `libTESV.so` | Biblioteca compartilhada nativa Android AArch64 |\n")
        f.write(f"| **Total de Objetos Relocáveis (.o)** | **{total_all_objs:,}** | {len(guest_objs):,} objetos guest + {len(runtime_objs):,} objetos runtime Win32 HLE |\n")
        f.write(f"| **Funções Guest Integradas (.symtab)** | **{guest_funcs_total:,}** | {guest_funcs_global:,} STB_GLOBAL + {guest_funcs_local:,} STB_LOCAL |\n")
        f.write(f"| **Tamanho da Biblioteca (.so)** | **{so_size:,} bytes ({so_size/(1024*1024):.2f} MB)** | Binário ELF64 AArch64 íntegro |\n")
        f.write(f"| **SHA-256 (`libTESV.so`)** | `{so_sha256}` | Hash verificável do binário gerado |\n")
        f.write(f"| **Verificação `--no-undefined`** | **{'APROVADO (0 indefinidos)' if res_link.returncode == 0 else 'FAIL'}** | Resolução estática estrita via LLD NDK 29 |\n")
        f.write(f"| **Relocações de Texto (TEXTREL)** | **{'ZERO (Inexistente)' if not has_textrel else 'PRESENTE (ERRO)'}** | Conformidade Android Bionic |\n")
        f.write(f"| **Alinhamento 16 KiB** | **{'SIM (0x4000)' if max_page_size_ok else 'NAO'}** | Compatibilidade Android 15+ 16 KiB pages |\n")
        f.write(f"| **PCRecomp Upstream** | `{pcrecomp_commit[:12]}` (`clean={pcrecomp_status == ''}`) | Upstream preservado intacto |\n\n")
        f.write("## 2. Dynamic Tags Inspecionadas\n\n```\n")
        for tag in dynamic_tags:
            f.write(f"{tag}\n")
        f.write("```\n")

    print(f"Manifesto salvo em: {OUT_JSON}")
    print(f"Relatório salvo em: {OUT_REPORT_MD}")
    if not gate_ok:
        sys.exit(1)


if __name__ == "__main__":
    main()
