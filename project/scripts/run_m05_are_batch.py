"""
SKYRECOM LE — M05-C09 Consolidated AOT Recovery Engine (ARE) Offline Pipeline.

Single canonical offline ARE pipeline connecting:
  1. Runtime ARE trap logs (JSONL emitted by are_engine.c via skyrecom_fatal_unresolved_target)
  2. Static PE/ELF/Capstone/dispatch-inventory target classification into all 10 canonical classes:
       - MISSING_FUNCTION
       - UNREGISTERED_PRESENT
       - ALT_ENTRY
       - THUNK
       - JUMP_TABLE
       - INTERNAL_BLOCK
       - WIN32_IMPORT
       - CALLBACK
       - CORRUPT_POINTER
       - DATA_REFERENCE
  3. CRT static closure audit (preserving the 400 already-recovered functions in recomp_batch_recovered.c)
  4. Controlled offline lifting via PCRecomp WaveLifter (with local recomp_override headers first),
     NDK 29 ARM64 compilation, dispatch table regeneration, and consolidated libTESV.so relink.

Safety policy:
  - Arbitrary executable bytes inside .text are NEVER blindly lifted as function entries.
  - Only verified MISSING_FUNCTION, THUNK, ALT_ENTRY, or verified CALLBACK targets may be lifted.
  - Existing 400 functions in recomp_batch_recovered.c are strictly preserved.
"""

import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
_sys.path.insert(0, _os.path.join(_SKYRECOM_WS, "project", "scripts"))
from toolchain_paths import NDK_BIN as _NDK_BIN
import argparse
import bisect
import json
import os
import subprocess
import sys
import time
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32, CS_OP_IMM
from elftools.elf.elffile import ELFFile

WORKSPACE = _SKYRECOM_WS
sys.path.insert(0, os.path.join(WORKSPACE, "project", "scripts"))
sys.path.insert(0, os.path.join(WORKSPACE, "tools", "pcrecomp", "tools", "pe"))
sys.path.insert(0, os.path.join(WORKSPACE, "tools", "pcrecomp", "tools", "disasm"))
sys.path.insert(0, os.path.join(WORKSPACE, "tools", "pcrecomp", "tools", "lift"))

from wave_lifter import WaveLifter

CLANG_PATH = _os.path.join(_NDK_BIN, 'clang.exe')
SO_PATH = os.path.join(WORKSPACE, "project", "recomp", "link", "libTESV.so")
PE_PATH = os.path.join(WORKSPACE, "The Elder Scrolls V Skyrim - Legendary Edition", "TESV.exe.unpacked.exe")
DISPATCH_INV_PATH = os.path.join(WORKSPACE, "project", "audit", "aot_objects", "native_dispatch_inventory.json")
OUT_BATCH_C = os.path.join(WORKSPACE, "project", "recomp", "generated", "campaign", "recomp_batch_recovered.c")
OUT_BATCH_O = os.path.join(WORKSPACE, "project", "recomp", "objects", "mass", "recomp_batch_recovered.o")
OUT_INCR_C = os.path.join(WORKSPACE, "project", "recomp", "generated", "campaign", "recomp_are_incremental.c")
OUT_INCR_O = os.path.join(WORKSPACE, "project", "recomp", "objects", "mass", "recomp_are_incremental.o")
GEN_DISPATCH_SCRIPT = os.path.join(WORKSPACE, "project", "scripts", "generate_dispatch_table.py")
LINK_SCRIPT = os.path.join(WORKSPACE, "project", "scripts", "run_m04h_consolidated_link.py")

LIFT_ELIGIBLE_CLASSES = {"MISSING_FUNCTION", "THUNK", "ALT_ENTRY", "CALLBACK", "SEH_FINALLY_FUNCLET"}


class AreOfflineAnalyzer:
    """Static PE + ELF + Native Dispatch Table classifier for unresolved runtime targets."""

    def __init__(self, pe_path=PE_PATH, so_path=SO_PATH, dispatch_inv_path=DISPATCH_INV_PATH):
        self.pe_path = pe_path
        self.so_path = so_path
        self.pe = pefile.PE(pe_path, fast_load=False)
        self.img_base = self.pe.OPTIONAL_HEADER.ImageBase
        self.img_end = self.img_base + self.pe.OPTIONAL_HEADER.SizeOfImage

        self.text_sec = [s for s in self.pe.sections if s.Name.startswith(b".text")][0]
        self.text_start = self.img_base + self.text_sec.VirtualAddress
        self.text_end = self.text_start + self.text_sec.Misc_VirtualSize
        self.text_raw = self.text_sec.PointerToRawData

        # Collect PE IAT slots
        self.iat_slots = {}
        if hasattr(self.pe, "DIRECTORY_ENTRY_IMPORT"):
            for entry in self.pe.DIRECTORY_ENTRY_IMPORT:
                dll = entry.dll.decode("utf-8", errors="replace").upper()
                for imp in entry.imports:
                    name = imp.name.decode("utf-8", errors="replace") if imp.name else f"ord_{imp.ordinal}"
                    self.iat_slots[imp.address] = f"{dll}!{name}"

        # Load ELF .symtab sub_XXXXXXXX symbols
        self.so_funcs = set()
        with open(so_path, "rb") as fp:
            elf = ELFFile(fp)
            sec = elf.get_section_by_name(".symtab")
            if sec:
                for sym in sec.iter_symbols():
                    if sym.name and sym.name.startswith("sub_") and len(sym.name) == 12:
                        try:
                            self.so_funcs.add(int(sym.name[4:], 16))
                        except ValueError:
                            pass
        self.sorted_so_funcs = sorted(self.so_funcs)

        # Load native dispatch table inventory (to distinguish present-in-ELF vs registered)
        self.dispatched_funcs = set()
        if os.path.exists(dispatch_inv_path):
            with open(dispatch_inv_path, "r", encoding="utf-8") as fp:
                inv = json.load(fp)
                for item in inv.get("functions", []):
                    va = item.get("va") if isinstance(item, dict) else item
                    if isinstance(va, str):
                        self.dispatched_funcs.add(int(va, 16))
                    elif isinstance(va, int):
                        self.dispatched_funcs.add(va)
        if not self.dispatched_funcs:
            self.dispatched_funcs = set(self.so_funcs)

        self.md = Cs(CS_ARCH_X86, CS_MODE_32)
        self.md.detail = True

    def read_guest_bytes(self, va, size):
        rva = va - self.img_base
        for s in self.pe.sections:
            if s.VirtualAddress <= rva < s.VirtualAddress + s.Misc_VirtualSize:
                off = rva - s.VirtualAddress + s.PointerToRawData
                if off + size <= len(self.pe.__data__):
                    return bytes(self.pe.__data__[off:off + size])
        return b""

    def read_guest_dword(self, va):
        b = self.read_guest_bytes(va, 4)
        return int.from_bytes(b, "little") if len(b) == 4 else 0

    def _section_for_va(self, va):
        rva = va - self.img_base
        for s in self.pe.sections:
            if s.VirtualAddress <= rva < s.VirtualAddress + s.Misc_VirtualSize:
                return s
        return None

    def _enclosing_function(self, va):
        """Find nearest known function start <= va and inspect whether va falls inside its span."""
        idx = bisect.bisect_right(self.sorted_so_funcs, va) - 1
        if idx < 0:
            return None, None
        prev_va = self.sorted_so_funcs[idx]
        next_va = self.sorted_so_funcs[idx + 1] if (idx + 1) < len(self.sorted_so_funcs) else self.text_end
        return prev_va, next_va

    def _is_inside_function_body(self, va, prev_va, next_va):
        """Disassemble from prev_va up to next_va (capped at 4 KiB) to check if va is an interior code/mid-insn address."""
        if prev_va is None or va <= prev_va or (va - prev_va) > 4096:
            return False, False
        span = min(next_va - prev_va, 4096)
        code = self.read_guest_bytes(prev_va, span)
        if not code:
            return False, False
        seen_ret_or_pad = False
        on_insn_boundary = False
        reached_va = False
        for insn in self.md.disasm(code, prev_va):
            if insn.address == va:
                on_insn_boundary = True
                reached_va = True
                break
            if insn.address < va < insn.address + insn.size:
                # Strictly mid-instruction!
                return True, False
            if insn.address > va:
                break
            if insn.mnemonic in ("int3", "ret", "retf"):
                seen_ret_or_pad = True
        if not reached_va:
            return False, False
        # If separated by int3 padding or ret boundary, va is a separate function/funclet/thunk after prev_va
        if seen_ret_or_pad:
            return False, True
        return True, on_insn_boundary

    def classify_target(self, target_va, transfer_type=1):
        """Classify target_va into one of the 10 canonical ARE classes with rationale."""
        # 1. Corrupt pointers / sentinels / out of image
        if target_va < 0x00401000 or target_va >= self.img_end or target_va == 0xDEAD0000:
            return {
                "target_va": f"0x{target_va:08X}",
                "classification": "CORRUPT_POINTER",
                "eligible_for_lift": False,
                "reason": "Address outside valid PE image bounds or sentinel value",
            }

        # 2. Win32 Import (IAT slot)
        if target_va in self.iat_slots or (0x0106B000 <= target_va < 0x0106B500):
            sym = self.iat_slots.get(target_va, "IAT_RANGE")
            return {
                "target_va": f"0x{target_va:08X}",
                "classification": "WIN32_IMPORT",
                "eligible_for_lift": False,
                "reason": f"PE IAT import slot ({sym}); resolve via Win32 HLE bridge, not guest lifter",
            }

        # 3. Non-executable PE sections -> DATA_REFERENCE
        sec = self._section_for_va(target_va)
        if sec is None:
            return {
                "target_va": f"0x{target_va:08X}",
                "classification": "CORRUPT_POINTER",
                "eligible_for_lift": False,
                "reason": "Address in unmapped gap between PE sections",
            }
        is_exec = bool(sec.Characteristics & 0x20000000)
        if not is_exec or not (self.text_start <= target_va < self.text_end):
            sec_name = sec.Name.rstrip(b"\x00").decode("ascii", errors="replace")
            return {
                "target_va": f"0x{target_va:08X}",
                "classification": "DATA_REFERENCE",
                "eligible_for_lift": False,
                "reason": f"Address lies in non-executable PE section {sec_name}",
            }

        # 4. Already present in libTESV.so .symtab
        if target_va in self.so_funcs:
            in_disp = target_va in self.dispatched_funcs
            return {
                "target_va": f"0x{target_va:08X}",
                "classification": "UNREGISTERED_PRESENT",
                "eligible_for_lift": False,
                "reason": (
                    f"sub_{target_va:08X} already exists in libTESV.so .symtab "
                    f"(registered_in_dispatch_inventory={in_disp}); re-generate dispatch table rather than re-lifting"
                ),
            }

        # 5. Inspect target bytes and disassembly
        code = self.read_guest_bytes(target_va, 32)
        if len(code) < 4:
            return {
                "target_va": f"0x{target_va:08X}",
                "classification": "CORRUPT_POINTER",
                "eligible_for_lift": False,
                "reason": "Unable to read target instruction bytes from .text",
            }

        # Padding bytes (INT3 / NOP sled)
        if code[0] == 0xCC or (code[0] == 0x90 and code[1] == 0x90 and code[2] == 0x90):
            return {
                "target_va": f"0x{target_va:08X}",
                "classification": "CORRUPT_POINTER",
                "eligible_for_lift": False,
                "reason": f"Target points to alignment padding (0x{code[0]:02X} 0x{code[1]:02X})",
            }

        insns = list(self.md.disasm(code, target_va))
        if not insns:
            return {
                "target_va": f"0x{target_va:08X}",
                "classification": "CORRUPT_POINTER",
                "eligible_for_lift": False,
                "reason": "Undecodable x86 instruction at target VA",
            }

        prev_va, next_va = self._enclosing_function(target_va)
        inside_body, on_boundary = self._is_inside_function_body(target_va, prev_va, next_va)
        if inside_body and not on_boundary:
            return {
                "target_va": f"0x{target_va:08X}",
                "classification": "CORRUPT_POINTER",
                "eligible_for_lift": False,
                "reason": f"Mid-instruction pointer inside known function sub_{prev_va:08X}",
            }

        # Check preceding byte for padding/ret boundary
        prev_byte = self.read_guest_bytes(target_va - 1, 1)
        preceded_by_boundary = (len(prev_byte) == 1 and prev_byte[0] in (0xCC, 0x90, 0xC3))

        # 6. Jump table dispatch
        if code[0] == 0xFF and code[1] == 0x24:
            return {
                "target_va": f"0x{target_va:08X}",
                "classification": "JUMP_TABLE",
                "eligible_for_lift": False,
                "reason": f"Indirect jump-table dispatch ({insns[0].mnemonic} {insns[0].op_str})",
            }

        # 7. Thunk patterns
        is_thunk = (
            (code[0] == 0xFF and code[1] == 0x25)
            or (code[0] == 0xFF and code[1] == 0x15 and len(code) >= 7 and code[6] in (0xC3, 0xC2))
            or (code[0] == 0xE9 and (preceded_by_boundary or not inside_body))
            or (code[0] == 0xE8 and len(code) >= 6 and code[5] in (0xC3, 0xC2) and (preceded_by_boundary or not inside_body))
        )
        if is_thunk:
            return {
                "target_va": f"0x{target_va:08X}",
                "classification": "THUNK",
                "eligible_for_lift": True,
                "reason": f"Verified thunk pattern ({insns[0].mnemonic} {insns[0].op_str})",
            }

        # 7b. MSVC SEH __finally / cleanup funclet pattern (e.g. push imm8; call __unlock; pop ecx; ret)
        is_seh_funclet = (
            len(insns) >= 3
            and insns[0].mnemonic == "push"
            and insns[1].mnemonic == "call"
            and any(i.mnemonic in ("ret", "retf") for i in insns[2:5])
        )
        if is_seh_funclet:
            return {
                "target_va": f"0x{target_va:08X}",
                "classification": "SEH_FINALLY_FUNCLET",
                "eligible_for_lift": True,
                "reason": f"MSVC SEH finally/cleanup funclet ({insns[0].mnemonic} {insns[0].op_str}; {insns[1].mnemonic} {insns[1].op_str}; ...; ret)",
            }

        # 8. Standard MSVC x86 function prologues
        is_prologue = (
            (code[0:3] == b"\x55\x8B\xEC")
            or (code[0:5] == b"\x8B\xFF\x55\x8B\xEC")
            or (code[0:2] in (b"\x83\xEC", b"\x81\xEC"))
            or (code[0:3] == b"\x6A\xFF\x68")
            or (code[0] == 0x6A and len(code) >= 7 and code[2] == 0x68 and code[7:8] == b"\xE8")  # push imm8; push imm32; call __SEH_prolog4
            or (code[0] == 0x56 and code[1:3] == b"\x8B\xF1")  # push esi; mov esi, ecx (thiscall)
            or (code[0:2] == b"\x8B\x44" and preceded_by_boundary)
            or (code[0:2] == b"\x33\xC0" and len(code) >= 3 and code[2] in (0xC3, 0xC2) and preceded_by_boundary)
            or (code[0] == 0xB8 and len(code) >= 6 and code[5] in (0xC3, 0xC2) and preceded_by_boundary)
        )

        if inside_body:
            # Inside enclosing function body: only ALT_ENTRY if it has a prologue/callback marker; otherwise INTERNAL_BLOCK!
            if is_prologue or transfer_type == 3:
                return {
                    "target_va": f"0x{target_va:08X}",
                    "classification": "ALT_ENTRY",
                    "eligible_for_lift": True,
                    "reason": f"Alternate entry point inside span of sub_{prev_va:08X} ({insns[0].mnemonic} {insns[0].op_str})",
                }
            return {
                "target_va": f"0x{target_va:08X}",
                "classification": "INTERNAL_BLOCK",
                "eligible_for_lift": False,
                "reason": f"Interior basic block inside sub_{prev_va:08X} ({insns[0].mnemonic} {insns[0].op_str}); refusing blind function lift",
            }

        if is_prologue or preceded_by_boundary:
            cls = "CALLBACK" if transfer_type == 3 else "MISSING_FUNCTION"
            return {
                "target_va": f"0x{target_va:08X}",
                "classification": cls,
                "eligible_for_lift": True,
                "reason": f"Verified function entry ({insns[0].mnemonic} {insns[0].op_str}, boundary={preceded_by_boundary}, prologue={is_prologue})",
            }

        # Conservative default: do NOT blindly lift arbitrary .text bytes!
        return {
            "target_va": f"0x{target_va:08X}",
            "classification": "INTERNAL_BLOCK",
            "eligible_for_lift": False,
            "reason": f"Unverified .text offset without prologue or padding boundary ({insns[0].mnemonic} {insns[0].op_str})",
        }

    def crt_static_closure(self):
        roots = set()
        for va in range(0x0106B464, 0x01076A98, 4):
            tgt = self.read_guest_dword(va)
            if tgt != 0:
                roots.add(tgt)
        for va in range(0x01076A9C, 0x01076ABC, 4):
            tgt = self.read_guest_dword(va)
            if tgt != 0:
                roots.add(tgt)

        queue = list(roots)
        visited = set(queue)
        missing_targets = set()
        direct_edges = 0

        while queue:
            curr = queue.pop(0)
            if not (self.text_start <= curr < self.text_end):
                continue
            code = self.read_guest_bytes(curr, 512)
            for insn in self.md.disasm(code, curr):
                tgt = None
                if insn.mnemonic in ("call", "jmp"):
                    if len(insn.operands) == 1 and insn.operands[0].type == CS_OP_IMM:
                        tgt = insn.operands[0].imm
                if tgt and (self.text_start <= tgt < self.text_end):
                    direct_edges += 1
                    if tgt not in self.so_funcs:
                        missing_targets.add(tgt)
                    if tgt not in visited:
                        visited.add(tgt)
                        queue.append(tgt)
                if insn.mnemonic in ("ret", "retf"):
                    break
                if insn.mnemonic == "jmp" and len(insn.operands) == 1 and insn.operands[0].type == CS_OP_IMM:
                    break

        return {
            "roots": len(roots),
            "vertices": len(visited),
            "direct_edges": direct_edges,
            "missing_targets": sorted(missing_targets),
        }


def compile_recovered_c(src_c, dst_o):
    """Compile recovered C chunk with local recomp_override FIRST and canonical headers."""
    cmd = [
        CLANG_PATH,
        "--target=aarch64-linux-android28",
        "-O2",
        "-Wno-error=implicit-function-declaration",
        "-Wno-implicit-function-declaration",
        "-c", src_c,
        "-o", dst_o,
        f"-I{os.path.join(WORKSPACE, 'project', 'runtime', 'include', 'recomp_override')}",
        f"-I{os.path.join(WORKSPACE, 'tools', 'pcrecomp', 'runtime', 'recomp32')}",
        f"-I{os.path.join(WORKSPACE, 'tools', 'pcrecomp', 'runtime', 'recomp32_cpu')}",
        f"-I{os.path.join(WORKSPACE, 'project', 'recomp', 'generated', 'headers')}",
        f"-I{os.path.join(WORKSPACE, 'project', 'runtime', 'include')}",
    ]
    return subprocess.run(cmd, capture_output=True, text=True)


def lift_candidates(candidate_vas):
    lifter = WaveLifter(PE_PATH)
    catalog_set = set(candidate_vas)
    lifted = []
    errors = []
    for va in sorted(candidate_vas):
        name = f"sub_{va:08X}"
        try:
            body, addr, fname, err = lifter.lift_single_function(va, catalog_set)
            if err:
                errors.append({"va": f"0x{va:08X}", "name": name, "error": str(err)})
            else:
                lifted.append({"va": va, "name": name, "body": body})
        except Exception as e:
            errors.append({"va": f"0x{va:08X}", "name": name, "error": str(e)})
    return lifted, errors


def process_trap_log(analyzer, trap_log_path, verify_lift=False, apply_recovery=False, report_path=None):
    traps = {}
    with open(trap_log_path, "r", encoding="utf-8") as fp:
        for line in fp:
            line = line.strip()
            if not line:
                continue
            try:
                rec = json.loads(line)
            except json.JSONDecodeError:
                continue
            if rec.get("event") != "ARE_TRAP":
                continue
            va = int(rec["target_va"], 16) if isinstance(rec["target_va"], str) else int(rec["target_va"])
            tt = int(rec.get("transfer_type", 1))
            if va not in traps:
                traps[va] = {"transfer_type": tt, "count": 1, "sample": rec}
            else:
                traps[va]["count"] += 1

    results = []
    eligible_vas = []
    class_counts = {}
    for va, info in sorted(traps.items()):
        cls_res = analyzer.classify_target(va, info["transfer_type"])
        cls_res["trap_count"] = info["count"]
        cls_res["caller_va"] = info["sample"].get("caller_va", "0x00000000")
        results.append(cls_res)
        c = cls_res["classification"]
        class_counts[c] = class_counts.get(c, 0) + 1
        if cls_res["eligible_for_lift"]:
            eligible_vas.append(va)

    print(f"Trap log analyzed: {trap_log_path}")
    print(f"  Unique targets: {len(results)}")
    for c, n in sorted(class_counts.items()):
        print(f"  {c:24s}: {n}")
    for r in results:
        print(f"    {r['target_va']} -> {r['classification']:22s} (lift={r['eligible_for_lift']}) | {r['reason']}")

    lifted_info = []
    lift_errors = []
    if eligible_vas and (verify_lift or apply_recovery):
        print(f"\nLifting {len(eligible_vas)} eligible ARE candidate(s) via WaveLifter...")
        lifted, lift_errors = lift_candidates(eligible_vas)
        for item in lifted:
            lifted_info.append({"va": f"0x{item['va']:08X}", "name": item["name"], "lines": item["body"].count("\n") + 1})
            print(f"  [LIFT OK] {item['name']} ({lifted_info[-1]['lines']} lines)")
        for err in lift_errors:
            print(f"  [LIFT ERR] {err['name']}: {err['error']}")

        if apply_recovery and lifted:
            # Write incremental recovery unit without ever overwriting recomp_batch_recovered.c!
            with open(OUT_INCR_C, "w", encoding="utf-8") as f:
                f.write("/* Auto-generated by SKYRECOM LE M05-C09 ARE Incremental Recovery */\n")
                f.write("#define RECOMP_GENERATED_CODE\n")
                f.write('#include "recomp_types.h"\n')
                f.write('#include "recomp_funcs.h"\n')
                f.write("#include <math.h>\n#include <string.h>\n\n")
                for item in lifted:
                    f.write(f"void {item['name']}(void);\n")
                f.write("\n")
                for item in lifted:
                    f.write(item["body"])
                    f.write("\n\n")
            res_c = compile_recovered_c(OUT_INCR_C, OUT_INCR_O)
            if res_c.returncode != 0:
                print("ERROR compiling incremental ARE object:", res_c.stderr[:600])
                sys.exit(1)
            subprocess.run([sys.executable, GEN_DISPATCH_SCRIPT], check=True)
            subprocess.run([sys.executable, LINK_SCRIPT], check=True)

    report = {
        "trap_log": trap_log_path,
        "unique_targets": len(results),
        "class_counts": class_counts,
        "targets": results,
        "lifted_verified": lifted_info,
        "lift_errors": lift_errors,
        "applied": bool(apply_recovery and lifted_info),
    }
    if report_path:
        os.makedirs(os.path.dirname(report_path), exist_ok=True)
        with open(report_path, "w", encoding="utf-8") as fp:
            json.dump(report, fp, indent=2)
    return report


def main():
    parser = argparse.ArgumentParser(description="SKYRECOM LE Consolidated ARE Offline Pipeline (M05-C09 / G06)")
    parser.add_argument("--from-trap-log", type=str, default=None, help="Process runtime ARE JSONL trap log")
    parser.add_argument("--recover-vas", nargs="*", default=None, help="Classify and optionally recover explicit hex VAs (+ transitive missing callees)")
    parser.add_argument("--verify-lift", action="store_true", help="Verify WaveLifter lifting on eligible candidates (no workspace mutation)")
    parser.add_argument("--apply", action="store_true", help="Emit incremental C/O unit (pass --no-relink to defer dispatch/link to grouped rebuild)")
    parser.add_argument("--no-relink", action="store_true", help="Skip dispatch table regeneration & link when batching with a grouped rebuild")
    parser.add_argument("--report", type=str, default=None, help="Optional JSON report path")
    parser.add_argument("--crt-closure", action="store_true", help="Run CRT _initterm static closure audit")
    args = parser.parse_args()

    t_start = time.time()
    print("=" * 80)
    print("  SKYRECOM LE — CONSOLIDATED AOT RECOVERY ENGINE (ARE)")
    print("=" * 80)

    analyzer = AreOfflineAnalyzer()
    print(f"Indexed guest functions in libTESV.so: {len(analyzer.so_funcs):,} (dispatch inventory: {len(analyzer.dispatched_funcs):,})")

    if args.recover_vas:
        seed_vas = sorted({int(v, 16) for v in args.recover_vas})
        # Also run a bounded transitive direct call/jmp closure over missing targets
        queue = list(seed_vas)
        seen = set(queue)
        all_missing = []
        while queue:
            va = queue.pop(0)
            cls = analyzer.classify_target(va, 3 if va == 0x00A5B000 else 1)
            all_missing.append(cls)
            if cls["eligible_for_lift"]:
                # Inspect direct calls / tail jmps inside this target for transitive missing callees
                code = analyzer.read_guest_bytes(va, 512)
                for insn in analyzer.md.disasm(code, va):
                    if insn.mnemonic == "int3" and insn.address > va:
                        break
                    if insn.mnemonic in ("call", "jmp") and len(insn.operands) == 1 and insn.operands[0].type == CS_OP_IMM:
                        tgt = insn.operands[0].imm & 0xFFFFFFFF
                        if analyzer.text_start <= tgt < analyzer.text_end and tgt not in analyzer.so_funcs and tgt not in seen:
                            # Skip local branch inside same function span
                            if insn.mnemonic == "jmp" and va <= tgt < va + 256:
                                continue
                            seen.add(tgt)
                            queue.append(tgt)
                    if insn.mnemonic in ("ret", "retf"):
                        break

        eligible = sorted({int(r["target_va"], 16) for r in all_missing if r["eligible_for_lift"]})
        class_counts = {}
        for r in all_missing:
            c = r["classification"]
            class_counts[c] = class_counts.get(c, 0) + 1
            print(f"  {r['target_va']} -> {c:22s} (lift={str(r['eligible_for_lift']):5s}) | {r['reason']}")
        print(f"\nSummary: {len(eligible)} lift-eligible / {len(all_missing)} analyzed -> {class_counts}")

        lifted_info, lift_errors = [], []
        if eligible and (args.verify_lift or args.apply):
            lifted, lift_errors = lift_candidates(eligible)
            for item in lifted:
                lifted_info.append({"va": f"0x{item['va']:08X}", "name": item["name"], "lines": item["body"].count("\n") + 1})
                print(f"  [LIFT OK] {item['name']} ({lifted_info[-1]['lines']} lines)")
            for err in lift_errors:
                print(f"  [LIFT ERR] {err['name']}: {err['error']}")
            if args.apply and lifted:
                with open(OUT_INCR_C, "w", encoding="utf-8") as f:
                    f.write("/* Auto-generated by SKYRECOM LE Guardian G06 ARE Incremental Recovery */\n")
                    f.write("#define RECOMP_GENERATED_CODE\n")
                    f.write('#include "recomp_types.h"\n')
                    f.write('#include "recomp_funcs.h"\n')
                    f.write("#include <math.h>\n#include <string.h>\n\n")
                    for item in lifted:
                        f.write(f"void {item['name']}(void);\n")
                    f.write("\n")
                    for item in lifted:
                        f.write(item["body"])
                        f.write("\n\n")
                res = compile_recovered_c(OUT_INCR_C, OUT_INCR_O)
                if res.returncode != 0:
                    print("ERROR compiling incremental ARE object:", res.stderr[:800])
                    sys.exit(1)
                print(f"Compiled {OUT_INCR_O} ({os.path.getsize(OUT_INCR_O):,} bytes)")
                if not args.no_relink:
                    subprocess.run([sys.executable, GEN_DISPATCH_SCRIPT], check=True)
                    subprocess.run([sys.executable, LINK_SCRIPT], check=True)
        if args.report:
            os.makedirs(os.path.dirname(args.report), exist_ok=True)
            with open(args.report, "w", encoding="utf-8") as fp:
                json.dump({
                    "analyzed": len(all_missing),
                    "class_counts": class_counts,
                    "targets": all_missing,
                    "lifted": lifted_info,
                    "lift_errors": lift_errors,
                    "applied": bool(args.apply and lifted_info),
                }, fp, indent=2)
        return

    if args.from_trap_log:
        process_trap_log(analyzer, args.from_trap_log, verify_lift=args.verify_lift, apply_recovery=args.apply, report_path=args.report)
        print(f"\nCompleted offline ARE trap processing in {time.time() - t_start:.2f}s.")
        return

    # Default or --crt-closure: verify static CRT closure (preserving existing 400 recovered functions)
    closure = analyzer.crt_static_closure()
    print(f"CRT static closure:")
    print(f"  Unique CRT roots   : {closure['roots']:,}")
    print(f"  Code vertices      : {closure['vertices']:,}")
    print(f"  Direct call edges  : {closure['direct_edges']:,}")
    print(f"  Missing in ELF     : {len(closure['missing_targets']):,}")

    if not closure["missing_targets"]:
        print("\n[OK] Zero missing functions in CRT static closure (400 batch-recovered functions preserved).")
        return

    classified = [analyzer.classify_target(va, 1) for va in closure["missing_targets"]]
    eligible = [int(r["target_va"], 16) for r in classified if r["eligible_for_lift"]]
    print(f"Classified missing CRT targets: {len(eligible)} lift-eligible / {len(classified)} total")
    if not args.apply:
        print("Dry-run mode (pass --apply to lift, compile, regenerate dispatch table, and relink).")
        return

    lifted, errors = lift_candidates(eligible)
    print(f"Lifted {len(lifted)} functions ({len(errors)} errors).")
    if lifted:
        with open(OUT_INCR_C, "w", encoding="utf-8") as f:
            f.write("/* Auto-generated by SKYRECOM LE M05-C09 ARE Incremental Recovery */\n")
            f.write("#define RECOMP_GENERATED_CODE\n")
            f.write('#include "recomp_types.h"\n')
            f.write('#include "recomp_funcs.h"\n')
            f.write("#include <math.h>\n#include <string.h>\n\n")
            for item in lifted:
                f.write(f"void {item['name']}(void);\n")
            f.write("\n")
            for item in lifted:
                f.write(item["body"])
                f.write("\n\n")
        res = compile_recovered_c(OUT_INCR_C, OUT_INCR_O)
        if res.returncode != 0:
            print("Compile error:", res.stderr[:800])
            sys.exit(1)
        subprocess.run([sys.executable, GEN_DISPATCH_SCRIPT], check=True)
        subprocess.run([sys.executable, LINK_SCRIPT], check=True)
    print(f"Completed in {time.time() - t_start:.2f}s.")


if __name__ == "__main__":
    main()
