#!/usr/bin/env python3
"""
SKYRECOM LE — Generic PE x86 Binary Map & Byte-Interval Coverage Engine (M07-B / M07-H)

Separates generic PE x86 executable analysis from TESV-specific paths.
Computes exact decoded x86 instruction byte intervals across compiled AOT C chunks,
identifies padding (`0xCC`/`0x90`/section tail) and embedded jump/constant tables in `.text`,
and produces tamper-evident, hash-bound binary map and coverage reports.
"""

from __future__ import annotations

import argparse
import datetime
import glob
import hashlib
import json
import os
import re
import struct
from dataclasses import dataclass
from typing import Dict, Iterable, List, Optional, Sequence, Set, Tuple

import capstone
import pefile

PROJECT_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
DEFAULT_PE_PATH = os.path.join(
    PROJECT_ROOT, "The Elder Scrolls V Skyrim - Legendary Edition", "TESV.exe.unpacked.exe"
)
DEFAULT_PILOT_DIR = os.path.join(PROJECT_ROOT, "project", "recomp", "generated", "pilot")
DEFAULT_CAMPAIGN_DIR = os.path.join(PROJECT_ROOT, "project", "recomp", "generated", "campaign")
DEFAULT_MASS_OBJ_DIR = os.path.join(PROJECT_ROOT, "project", "recomp", "objects", "mass")
DEFAULT_SO_PATH = os.path.join(PROJECT_ROOT, "project", "recomp", "link", "libTESV.so")
DEFAULT_DISPATCH_INV = os.path.join(
    PROJECT_ROOT, "project", "audit", "aot_objects", "native_dispatch_inventory.json"
)
DEFAULT_DIFF_JSON = os.path.join(
    PROJECT_ROOT, "project", "audit", "differential", "m05c_differential_results.json"
)
DEFAULT_ARE_AUDIT_DIR = os.path.join(PROJECT_ROOT, "project", "audit", "are")

FUNC_DEF_RE = re.compile(r"^void\s+sub_([0-9A-Fa-f]{8})\(void\)\s*\{", re.MULTILINE)
INSN_COMMENT_RE = re.compile(r"/\*\s*0x([0-9A-Fa-f]{6,8}):")

# Byte states in `.text` map
STATE_GAP = 0
STATE_AOT = 1
STATE_PADDING = 2
STATE_EMBEDDED_DATA = 3
STATE_QUARANTINED = 4
STATE_DISCOVERED_NON_AOT = 5


def sha256_file(path: str) -> Optional[str]:
    if not os.path.exists(path):
        return None
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1048576), b""):
            h.update(chunk)
    return h.hexdigest()


def collect_compiled_chunk_files(
    pilot_dir: str,
    campaign_dir: str,
    mass_obj_dir: Optional[str] = None,
    include_uncompiled_m07: bool = False,
) -> List[str]:
    """Return canonical generated `recomp_*.c` paths (excluding `recomp_part.c`)."""
    mass_objs: Optional[Set[str]] = None
    if mass_obj_dir and os.path.isdir(mass_obj_dir) and not include_uncompiled_m07:
        mass_objs = {
            f[:-2] + ".c"
            for f in os.listdir(mass_obj_dir)
            if f.startswith("recomp_") and f.endswith(".o")
        }

    candidates: List[str] = []
    for directory in (pilot_dir, campaign_dir):
        if not os.path.isdir(directory):
            continue
        for p in sorted(glob.glob(os.path.join(directory, "recomp_*.c"))):
            base = os.path.basename(p)
            if base == "recomp_part.c":
                continue
            if mass_objs is not None and base not in mass_objs:
                continue
            candidates.append(p)
    return candidates


def merge_intervals(intervals: Iterable[Tuple[int, int]]) -> List[Tuple[int, int]]:
    ordered = sorted(intervals)
    if not ordered:
        return []
    merged: List[Tuple[int, int]] = [ordered[0]]
    for s, e in ordered[1:]:
        ls, le = merged[-1]
        if s <= le:
            if e > le:
                merged[-1] = (ls, e)
        else:
            merged.append((s, e))
    return merged


@dataclass
class PeLayout:
    image_base: int
    entry_point: int
    text_va: int
    text_vsize: int
    text_end: int
    text_raw_offset: int
    text_raw_size: int
    text_bytes: bytes
    sections: List[Dict]
    iat_slots: Dict[int, str]
    tls_callbacks: List[int]
    se_handlers: List[int]
    reloc_sites: Set[int]
    reloc_targets_into_text: Dict[int, List[int]]


class PeBinaryAnalyzer:
    """Generic PE32 x86 analyzer and AOT byte-interval mapper."""

    def __init__(self, pe_path: str):
        self.pe_path = pe_path
        self.pe = pefile.PE(pe_path, fast_load=False)
        self.image_base = self.pe.OPTIONAL_HEADER.ImageBase
        self.entry_point = self.image_base + self.pe.OPTIONAL_HEADER.AddressOfEntryPoint
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        self.md.detail = False
        self.layout = self._parse_layout()

    def _parse_layout(self) -> PeLayout:
        sections = []
        text_sec = None
        for sec in self.pe.sections:
            name = sec.Name.rstrip(b"\x00").decode("ascii", errors="replace")
            va = self.image_base + sec.VirtualAddress
            vsize = sec.Misc_VirtualSize
            info = {
                "name": name,
                "va": va,
                "va_hex": f"0x{va:08X}",
                "vsize": vsize,
                "raw_offset": sec.PointerToRawData,
                "raw_size": sec.SizeOfRawData,
                "characteristics": f"0x{sec.Characteristics:08X}",
                "executable": bool(sec.Characteristics & 0x20000000),
                "readable": bool(sec.Characteristics & 0x40000000),
                "writable": bool(sec.Characteristics & 0x80000000),
            }
            sections.append(info)
            if name == ".text":
                text_sec = sec

        if text_sec is None:
            raise RuntimeError("PE file lacks `.text` section")

        text_va = self.image_base + text_sec.VirtualAddress
        text_vsize = text_sec.Misc_VirtualSize
        text_end = text_va + text_vsize
        text_bytes = self.pe.__data__[
            text_sec.PointerToRawData : text_sec.PointerToRawData + min(text_sec.SizeOfRawData, text_vsize)
        ]
        if len(text_bytes) < text_vsize:
            text_bytes = text_bytes + b"\x00" * (text_vsize - len(text_bytes))

        # IAT map
        iat_slots: Dict[int, str] = {}
        if hasattr(self.pe, "DIRECTORY_ENTRY_IMPORT"):
            for entry in self.pe.DIRECTORY_ENTRY_IMPORT:
                dll = entry.dll.decode("ascii", errors="replace")
                for imp in entry.imports:
                    name = (
                        imp.name.decode("ascii", errors="replace")
                        if imp.name
                        else f"ord_{imp.ordinal}"
                    )
                    iat_slots[imp.address] = f"{dll}!{name}"

        # TLS callbacks
        tls_callbacks: List[int] = []
        if hasattr(self.pe, "DIRECTORY_ENTRY_TLS") and self.pe.DIRECTORY_ENTRY_TLS:
            cb_array_va = self.pe.DIRECTORY_ENTRY_TLS.struct.AddressOfCallBacks
            if cb_array_va:
                rva = cb_array_va - self.image_base
                while True:
                    val = self.pe.get_dword_at_rva(rva)
                    if not val:
                        break
                    tls_callbacks.append(val)
                    rva += 4

        # SafeSEH handler table
        se_handlers: List[int] = []
        if hasattr(self.pe, "DIRECTORY_ENTRY_LOAD_CONFIG") and self.pe.DIRECTORY_ENTRY_LOAD_CONFIG:
            lc = self.pe.DIRECTORY_ENTRY_LOAD_CONFIG.struct
            table_va = getattr(lc, "SEHandlerTable", 0)
            count = getattr(lc, "SEHandlerCount", 0)
            if table_va and count:
                base_rva = table_va - self.image_base
                for i in range(count):
                    hrva = self.pe.get_dword_at_rva(base_rva + i * 4)
                    if hrva:
                        se_handlers.append(self.image_base + hrva)

        # Relocations
        reloc_sites: Set[int] = set()
        reloc_targets_into_text: Dict[int, List[int]] = {}
        if hasattr(self.pe, "DIRECTORY_ENTRY_BASERELOC"):
            for block in self.pe.DIRECTORY_ENTRY_BASERELOC:
                for entry in block.entries:
                    if entry.type == 3:  # IMAGE_REL_BASED_HIGHLOW
                        site_va = self.image_base + entry.rva
                        reloc_sites.add(site_va)
                        try:
                            target = self.pe.get_dword_at_rva(entry.rva)
                        except pefile.PEFormatError:
                            continue
                        if text_va <= target < text_end:
                            reloc_targets_into_text.setdefault(target, []).append(site_va)

        return PeLayout(
            image_base=self.image_base,
            entry_point=self.entry_point,
            text_va=text_va,
            text_vsize=text_vsize,
            text_end=text_end,
            text_raw_offset=text_sec.PointerToRawData,
            text_raw_size=text_sec.SizeOfRawData,
            text_bytes=text_bytes,
            sections=sections,
            iat_slots=iat_slots,
            tls_callbacks=tls_callbacks,
            se_handlers=se_handlers,
            reloc_sites=reloc_sites,
            reloc_targets_into_text=reloc_targets_into_text,
        )

    def va_to_text_off(self, va: int) -> int:
        return va - self.layout.text_va

    def in_text(self, va: int) -> bool:
        return self.layout.text_va <= va < self.layout.text_end

    def decode_insn_size(self, va: int) -> int:
        off = va - self.layout.text_va
        if off < 0 or off >= self.layout.text_vsize:
            return 0
        chunk = self.layout.text_bytes[off : min(off + 15, self.layout.text_vsize)]
        for insn in self.md.disasm(chunk, va, count=1):
            return insn.size
        return 0

    def extract_aot_coverage(self, chunk_files: Sequence[str]) -> Dict:
        """Scan compiled `recomp_*.c` files for functions and exact decoded instruction intervals."""
        func_vas: Set[int] = set()
        insn_vas: Set[int] = set()
        per_chunk_counts: Dict[str, int] = {}

        for path in chunk_files:
            with open(path, "r", encoding="utf-8", errors="ignore") as f:
                text = f.read()
            fvas = [int(m, 16) for m in FUNC_DEF_RE.findall(text)]
            func_vas.update(fvas)
            per_chunk_counts[os.path.basename(path)] = len(fvas)
            for m in INSN_COMMENT_RE.findall(text):
                va = int(m, 16)
                if self.in_text(va):
                    insn_vas.add(va)

        text_va = self.layout.text_va
        text_vsize = self.layout.text_vsize
        text_bytes = self.layout.text_bytes
        state = bytearray(text_vsize)  # 0=gap, 1=AOT
        insn_sizes: Dict[int, int] = {}
        decode_failures = 0

        # Decode every AOT instruction VA with Capstone disasm_lite (fast tuple API)
        md_disasm_lite = self.md.disasm_lite
        for va in sorted(insn_vas):
            off = va - text_va
            sz = 0
            for _addr, isz, _mnem, _op in md_disasm_lite(text_bytes[off : off + 15], va, count=1):
                sz = isz
                break
            if sz <= 0:
                decode_failures += 1
                sz = 1
            insn_sizes[va] = sz
            end_off = min(off + sz, text_vsize)
            state[off:end_off] = b"\x01" * (end_off - off)

        # Build merged AOT intervals
        aot_intervals: List[Tuple[int, int]] = []
        i = 0
        n = text_vsize
        while i < n:
            if state[i] == STATE_AOT:
                j = i + 1
                while j < n and state[j] == STATE_AOT:
                    j += 1
                aot_intervals.append((text_va + i, text_va + j))
                i = j
            else:
                i += 1

        return {
            "func_vas": sorted(func_vas),
            "insn_vas": sorted(insn_vas),
            "insn_sizes": insn_sizes,
            "decode_failures": decode_failures,
            "state": state,
            "aot_intervals": aot_intervals,
            "aot_covered_bytes": sum(e - s for s, e in aot_intervals),
            "chunk_file_count": len(chunk_files),
        }

    def detect_embedded_data_and_padding(self, state: bytearray) -> Dict:
        """
        Conservatively identify verified embedded data tables and alignment padding
        within uncovered regions of `.text`.
        """
        text_va = self.layout.text_va
        text_vsize = self.layout.text_vsize
        text_bytes = self.layout.text_bytes
        reloc_sites = self.layout.reloc_sites

        # 1) Embedded jump tables / VA pointer tables in uncovered `.text` bytes:
        # Look for runs of >= 2 consecutive 4-byte aligned `.reloc` sites inside `.text`
        # whose DWORD values point inside `.text` (classic MSVC switch jump tables in `.text`),
        # and verify none of their bytes are already STATE_AOT.
        text_reloc_sites = sorted(
            s for s in reloc_sites if self.layout.text_va <= s <= self.layout.text_end - 4
        )
        embedded_data_ranges: List[Tuple[int, int, str]] = []
        idx = 0
        while idx < len(text_reloc_sites):
            run_start = text_reloc_sites[idx]
            run_end = run_start + 4
            valid_targets = True
            k = idx
            while k < len(text_reloc_sites):
                site = text_reloc_sites[k]
                if k > idx and site != run_end:
                    break
                off = site - text_va
                if any(state[off : off + 4]):
                    valid_targets = False
                    break
                target = struct.unpack_from("<I", text_bytes, off)[0]
                if not self.in_text(target):
                    valid_targets = False
                    break
                run_end = site + 4
                k += 1
            if valid_targets and (run_end - run_start) >= 8:
                off_s = run_start - text_va
                off_e = run_end - text_va
                state[off_s:off_e] = b"\x03" * (off_e - off_s)
                embedded_data_ranges.append((run_start, run_end, "text_reloc_jump_table"))
                idx = k
            else:
                idx += 1

        # 2) Also check indirect jump table references in `.text` instructions? (Already captured if reloc!)
        # Check trailing zero bytes at the very end of `.text` (section padding after last code/data byte)
        tail_zero_bytes = 0
        pos = text_vsize - 1
        while pos >= 0 and state[pos] == STATE_GAP and text_bytes[pos] == 0x00:
            tail_zero_bytes += 1
            pos -= 1
        if tail_zero_bytes > 0:
            start_tail = text_vsize - tail_zero_bytes
            state[start_tail:text_vsize] = b"\x02" * tail_zero_bytes

        # 3) Uncovered runs of `0xCC` (int3 padding, >=1 byte) and `0x90` (nop padding, >=2 bytes)
        cc_padding_bytes = 0
        nop_padding_bytes = 0
        i = 0
        while i < text_vsize:
            if state[i] != STATE_GAP:
                i += 1
                continue
            b = text_bytes[i]
            if b == 0xCC:
                j = i + 1
                while j < text_vsize and state[j] == STATE_GAP and text_bytes[j] == 0xCC:
                    j += 1
                state[i:j] = b"\x02" * (j - i)
                cc_padding_bytes += j - i
                i = j
            elif b == 0x90:
                j = i + 1
                while j < text_vsize and state[j] == STATE_GAP and text_bytes[j] == 0x90:
                    j += 1
                if j - i >= 2:
                    state[i:j] = b"\x02" * (j - i)
                    nop_padding_bytes += j - i
                i = j
            else:
                i += 1

        return {
            "embedded_data_tables": len(embedded_data_ranges),
            "embedded_data_bytes": sum(e - s for s, e, _ in embedded_data_ranges),
            "cc_padding_bytes": cc_padding_bytes,
            "nop_padding_bytes": nop_padding_bytes,
            "tail_zero_bytes": tail_zero_bytes,
            "padding_bytes": cc_padding_bytes + nop_padding_bytes + tail_zero_bytes,
        }


def summarize_gap_intervals(
    state: bytearray, text_va: int, text_bytes: bytes, target_state: int = STATE_GAP, limit: int = 200
) -> Tuple[int, int, List[Dict]]:
    total_bytes = 0
    interval_count = 0
    largest: List[Tuple[int, int, int]] = []
    i = 0
    n = len(state)
    while i < n:
        if state[i] == target_state:
            j = i + 1
            while j < n and state[j] == target_state:
                j += 1
            sz = j - i
            total_bytes += sz
            interval_count += 1
            largest.append((sz, text_va + i, text_va + j))
            i = j
        else:
            i += 1
    largest.sort(reverse=True)
    top_gaps = [
        {
            "start_va": f"0x{s:08X}",
            "end_va": f"0x{e:08X}",
            "size_bytes": sz,
            "head_hex": text_bytes[s - text_va : min(s - text_va + 16, n)].hex(),
        }
        for sz, s, e in largest[:limit]
    ]
    return total_bytes, interval_count, top_gaps


def build_binary_map_and_coverage(
    phase: str,
    pe_path: str = DEFAULT_PE_PATH,
    pilot_dir: str = DEFAULT_PILOT_DIR,
    campaign_dir: str = DEFAULT_CAMPAIGN_DIR,
    mass_obj_dir: str = DEFAULT_MASS_OBJ_DIR,
    so_path: str = DEFAULT_SO_PATH,
    dispatch_inv_path: str = DEFAULT_DISPATCH_INV,
    diff_json_path: str = DEFAULT_DIFF_JSON,
    out_dir: str = DEFAULT_ARE_AUDIT_DIR,
    discovery_manifest_path: Optional[str] = None,
    quarantine_path: Optional[str] = None,
    include_uncompiled_m07: bool = False,
) -> Tuple[Dict, Dict]:
    os.makedirs(out_dir, exist_ok=True)
    analyzer = PeBinaryAnalyzer(pe_path)
    chunk_files = collect_compiled_chunk_files(
        pilot_dir,
        campaign_dir,
        mass_obj_dir=mass_obj_dir,
        include_uncompiled_m07=include_uncompiled_m07,
    )
    aot = analyzer.extract_aot_coverage(chunk_files)
    state: bytearray = aot["state"]
    pad_info = analyzer.detect_embedded_data_and_padding(state)

    # Optional quarantine / discovered-non-AOT overlay on remaining GAP bytes
    quarantined_vas: Set[int] = set()
    discovered_non_aot_vas: Set[int] = set()
    quarantine_counts: Dict[str, int] = {}
    if quarantine_path and os.path.exists(quarantine_path):
        qdata = json.loads(open(quarantine_path, "r", encoding="utf-8").read())
        for item in qdata.get("entries", []):
            va = int(item["va"], 16) if isinstance(item["va"], str) else int(item["va"])
            reason = item.get("category", "QUARANTINED")
            quarantine_counts[reason] = quarantine_counts.get(reason, 0) + 1
            sz = int(item.get("byte_span", 0) or 0)
            if analyzer.in_text(va) and sz > 0:
                off = va - analyzer.layout.text_va
                end_off = min(off + sz, analyzer.layout.text_vsize)
                for p in range(off, end_off):
                    if state[p] == STATE_GAP:
                        state[p] = STATE_QUARANTINED
                quarantined_vas.add(va)

    if discovery_manifest_path and os.path.exists(discovery_manifest_path):
        ddata = json.loads(open(discovery_manifest_path, "r", encoding="utf-8").read())
        for item in ddata.get("candidates", []):
            if item.get("state") in ("STRUCTURALLY_VALIDATED", "DISCOVERED") and item.get("aot_compiled") is False:
                va = int(item["va"], 16) if isinstance(item["va"], str) else int(item["va"])
                sz = int(item.get("byte_span", 0) or 0)
                if analyzer.in_text(va) and sz > 0:
                    off = va - analyzer.layout.text_va
                    end_off = min(off + sz, analyzer.layout.text_vsize)
                    for p in range(off, end_off):
                        if state[p] == STATE_GAP:
                            state[p] = STATE_DISCOVERED_NON_AOT
                    discovered_non_aot_vas.add(va)

    gap_bytes, gap_intervals_count, top_gaps = summarize_gap_intervals(
        state, analyzer.layout.text_va, analyzer.layout.text_bytes, STATE_GAP, limit=250
    )
    quarantined_gap_bytes = state.count(STATE_QUARANTINED)
    discovered_non_aot_bytes = state.count(STATE_DISCOVERED_NON_AOT)

    text_vsize = analyzer.layout.text_vsize
    aot_bytes = aot["aot_covered_bytes"]
    pad_bytes = pad_info["padding_bytes"]
    emb_bytes = pad_info["embedded_data_bytes"]
    effective_code_bytes = text_vsize - pad_bytes - emb_bytes

    assert (
        aot_bytes
        + pad_bytes
        + emb_bytes
        + quarantined_gap_bytes
        + discovered_non_aot_bytes
        + gap_bytes
        == text_vsize
    ), "Byte-state partition invariant failed!"

    # Differential / Dispatch cross-reference
    dispatch_count = None
    if os.path.exists(dispatch_inv_path):
        dinv = json.loads(open(dispatch_inv_path, "r", encoding="utf-8").read())
        dispatch_count = dinv.get("eligible_functions") or dinv.get("total_dispatch_entries") or dinv.get("total_entries")

    sem_tested_pass = 0
    sem_tested_inconclusive = 0
    sem_tested_mismatch = 0
    if os.path.exists(diff_json_path):
        diff = json.loads(open(diff_json_path, "r", encoding="utf-8").read())
        for r in diff.get("results", []):
            st = r.get("status")
            if st == "PASS":
                sem_tested_pass += 1
            elif st == "MISMATCH":
                sem_tested_mismatch += 1
            elif st == "INCONCLUSIVE":
                sem_tested_inconclusive += 1

    pe_sha = sha256_file(pe_path)
    so_sha = sha256_file(so_path)
    now_utc = datetime.datetime.now(datetime.timezone.utc).isoformat()

    binary_map = {
        "schema_version": "m07_binary_map_v1",
        "phase": phase,
        "generated_at_utc": now_utc,
        "bindings": {
            "pe_path": pe_path,
            "pe_sha256": pe_sha,
            "libTESV_so_path": so_path,
            "libTESV_so_sha256": so_sha,
            "libTESV_so_size_bytes": os.path.getsize(so_path) if os.path.exists(so_path) else None,
        },
        "pe_structure": {
            "image_base": f"0x{analyzer.layout.image_base:08X}",
            "entry_point": f"0x{analyzer.layout.entry_point:08X}",
            "text_va": f"0x{analyzer.layout.text_va:08X}",
            "text_end_va": f"0x{analyzer.layout.text_end:08X}",
            "text_vsize": text_vsize,
            "text_raw_offset": analyzer.layout.text_raw_offset,
            "text_raw_size": analyzer.layout.text_raw_size,
            "sections": analyzer.layout.sections,
            "iat_slot_count": len(analyzer.layout.iat_slots),
            "tls_callbacks": [f"0x{x:08X}" for x in analyzer.layout.tls_callbacks],
            "safeseh_handler_count": len(analyzer.layout.se_handlers),
            "safeseh_handlers": [f"0x{x:08X}" for x in analyzer.layout.se_handlers],
            "reloc_site_count": len(analyzer.layout.reloc_sites),
            "reloc_unique_text_targets": len(analyzer.layout.reloc_targets_into_text),
        },
        "aot_inventory": {
            "compiled_chunk_files": aot["chunk_file_count"],
            "aot_function_count": len(aot["func_vas"]),
            "dispatch_table_count": dispatch_count,
            "decoded_instruction_count": len(aot["insn_vas"]),
            "capstone_decode_failures": aot["decode_failures"],
            "merged_aot_interval_count": len(aot["aot_intervals"]),
        },
        "top_uncovered_gaps": top_gaps,
    }

    coverage_report = {
        "schema_version": "m07_coverage_v1",
        "phase": phase,
        "generated_at_utc": now_utc,
        "bindings": binary_map["bindings"],
        "text_partition_bytes": {
            "text_total_vsize": text_vsize,
            "aot_covered_code_bytes": aot_bytes,
            "padding_bytes_total": pad_bytes,
            "padding_breakdown": {
                "int3_cc_bytes": pad_info["cc_padding_bytes"],
                "nop_90_run_bytes": pad_info["nop_padding_bytes"],
                "section_tail_zero_bytes": pad_info["tail_zero_bytes"],
            },
            "embedded_data_bytes_total": emb_bytes,
            "embedded_data_tables": pad_info["embedded_data_tables"],
            "quarantined_gap_bytes": quarantined_gap_bytes,
            "discovered_non_aot_gap_bytes": discovered_non_aot_bytes,
            "unclassified_gap_bytes": gap_bytes,
            "unclassified_gap_intervals": gap_intervals_count,
            "effective_code_bytes_excl_padding_data": effective_code_bytes,
        },
        "percentages": {
            "aot_of_total_text_pct": round(100.0 * aot_bytes / text_vsize, 4),
            "aot_of_effective_code_pct": round(100.0 * aot_bytes / effective_code_bytes, 4)
            if effective_code_bytes
            else 0.0,
            "padding_of_total_text_pct": round(100.0 * pad_bytes / text_vsize, 4),
            "embedded_data_of_total_text_pct": round(100.0 * emb_bytes / text_vsize, 4),
            "unclassified_gap_of_total_text_pct": round(100.0 * gap_bytes / text_vsize, 4),
            "accounted_total_pct": round(
                100.0
                * (
                    aot_bytes
                    + pad_bytes
                    + emb_bytes
                    + quarantined_gap_bytes
                    + discovered_non_aot_bytes
                )
                / text_vsize,
                4,
            ),
        },
        "function_and_validation_counts": {
            "aot_compiled_functions": len(aot["func_vas"]),
            "dispatch_integrated_functions": dispatch_count,
            "quarantined_items": sum(quarantine_counts.values()),
            "quarantine_breakdown": quarantine_counts,
            "semantic_differential_pass": sem_tested_pass,
            "semantic_differential_inconclusive": sem_tested_inconclusive,
            "semantic_differential_mismatch": sem_tested_mismatch,
        },
        "honest_claims": {
            "coverage_method": "Exact Capstone x86-32 decoded instruction byte intervals summed without overlap across compiled AOT C chunks",
            "full_semantic_equivalence_certified": False,
        },
    }

    suffix = "baseline" if phase == "baseline" else "final"
    map_out = os.path.join(out_dir, f"m07_binary_map_{suffix}.json")
    cov_out = os.path.join(out_dir, f"m07_coverage_{suffix}.json")
    with open(map_out, "w", encoding="utf-8") as f:
        json.dump(binary_map, f, indent=2)
    with open(cov_out, "w", encoding="utf-8") as f:
        json.dump(coverage_report, f, indent=2)

    return binary_map, coverage_report


def main() -> int:
    ap = argparse.ArgumentParser(description="SKYRECOM LE Canonical Binary Map & Byte Coverage Engine")
    ap.add_argument("--phase", choices=["baseline", "final"], default="baseline")
    ap.add_argument("--pe", default=DEFAULT_PE_PATH)
    ap.add_argument("--so", default=DEFAULT_SO_PATH)
    ap.add_argument("--discovery-manifest", default=None)
    ap.add_argument("--quarantine", default=None)
    ap.add_argument("--out-dir", default=DEFAULT_ARE_AUDIT_DIR)
    args = ap.parse_args()

    bmap, cov = build_binary_map_and_coverage(
        phase=args.phase,
        pe_path=args.pe,
        so_path=args.so,
        out_dir=args.out_dir,
        discovery_manifest_path=args.discovery_manifest,
        quarantine_path=args.quarantine,
    )
    print(json.dumps({
        "phase": args.phase,
        "pe_sha256": cov["bindings"]["pe_sha256"],
        "libTESV_so_sha256": cov["bindings"]["libTESV_so_sha256"],
        "aot_compiled_functions": cov["function_and_validation_counts"]["aot_compiled_functions"],
        "decoded_instructions": bmap["aot_inventory"]["decoded_instruction_count"],
        "text_partition_bytes": cov["text_partition_bytes"],
        "percentages": cov["percentages"],
    }, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
