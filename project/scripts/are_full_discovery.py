#!/usr/bin/env python3
"""
SKYRECOM LE — Generic Full-Binary ARE Discovery, Classification, Quarantine & Convergence (M07-C..F, J)

Separates reusable PE32 x86 discovery & convergence primitives (`GenericPeDiscoveryEngine`)
from TESV-specific paths and census adapters.
Reuses canonical `PeBinaryAnalyzer` (`are_binary_map.py`), `WaveLifter` (`wave_lifter.py`),
and `mass_production_factory.py` (max 5 Clang workers, PCH + content-hash caching).
"""

from __future__ import annotations

import argparse
import bisect
import datetime
import glob
import json
import os
import re
import struct
import subprocess
import sys
import time
from dataclasses import dataclass, field
from typing import Dict, List, Optional, Sequence, Set, Tuple

import capstone

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

from are_binary_map import (  # noqa: E402
    DEFAULT_ARE_AUDIT_DIR,
    DEFAULT_CAMPAIGN_DIR,
    DEFAULT_MASS_OBJ_DIR,
    DEFAULT_PE_PATH,
    DEFAULT_PILOT_DIR,
    DEFAULT_SO_PATH,
    PeBinaryAnalyzer,
    STATE_AOT,
    STATE_EMBEDDED_DATA,
    STATE_GAP,
    STATE_PADDING,
    collect_compiled_chunk_files,
    sha256_file,
)
from wave_lifter import WaveLifter  # noqa: E402

PROJECT_ROOT = os.path.abspath(os.path.join(SCRIPT_DIR, "..", ".."))
DEFAULT_CENSUS_PATH = os.path.join(PROJECT_ROOT, "project", "discovery", "candidates", "unified_census.json")
DEFAULT_FACTORY_SCRIPT = os.path.join(SCRIPT_DIR, "mass_production_factory.py")

SUB_CALL_RE = re.compile(r"\bsub_([0-9A-Fa-f]{8})\b")
ITAIL_CONST_RE = re.compile(r"\bRECOMP_ITAIL\(0x([0-9A-Fa-f]{6,8})u\)")
LIFT_INSN_RE = re.compile(r"/\*\s*0x([0-9A-Fa-f]{6,8}):")

ELIGIBLE_CLASSES = {
    "FUNCTION_ENTRY",
    "CALLBACK",
    "VIRTUAL_METHOD",
    "THUNK",
    "TAIL_CALL_TARGET",
    "SEH_HANDLER",
    "SEH_FINALLY_FUNCLET",
}

QUARANTINE_CLASSES = {
    "INTERNAL_BLOCK",
    "ALTERNATIVE_ENTRY",
    "MID_INSTRUCTION",
    "JUMP_TABLE_TARGET",
    "DATA",
    "PADDING",
    "INVALID",
    "AMBIGUOUS",
    "UNRESOLVED",
}


@dataclass
class CandidateEvidence:
    va: int
    channels: Set[str] = field(default_factory=set)
    census_kind: Optional[str] = None
    census_reasons: List[str] = field(default_factory=list)
    reloc_sources: Set[str] = field(default_factory=set)
    is_tls: bool = False
    is_safeseh: bool = False
    is_eh_funclet: bool = False
    is_rtti_vtable: bool = False
    is_jump_table_target: bool = False
    rtti_class: Optional[str] = None
    preceded_by_boundary_hint: bool = False


class GenericPeDiscoveryEngine:
    """Generic PE32 x86 multi-channel code discovery, structural validator, and convergence driver."""

    def __init__(
        self,
        pe_path: str,
        pilot_dir: str,
        campaign_dir: str,
        mass_obj_dir: str,
        audit_dir: str,
        census_path: Optional[str] = None,
    ):
        self.pe_path = pe_path
        self.pilot_dir = pilot_dir
        self.campaign_dir = campaign_dir
        self.mass_obj_dir = mass_obj_dir
        self.audit_dir = audit_dir
        self.census_path = census_path

        os.makedirs(self.audit_dir, exist_ok=True)
        self.analyzer = PeBinaryAnalyzer(pe_path)
        self.layout = self.analyzer.layout
        self.pe = self.analyzer.pe
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        self.md.detail = True

        self.chunk_files = collect_compiled_chunk_files(
            pilot_dir, campaign_dir, mass_obj_dir=mass_obj_dir
        )
        self.aot = self.analyzer.extract_aot_coverage(self.chunk_files)
        self.pad_info = self.analyzer.detect_embedded_data_and_padding(self.aot["state"])
        self.state: bytearray = self.aot["state"]

        self.aot_func_set: Set[int] = set(self.aot["func_vas"])
        self.sorted_aot_funcs: List[int] = list(self.aot["func_vas"])
        self.aot_insn_set: Set[int] = set(self.aot["insn_vas"])

        # Track per-function end VA from baseline instruction spans (conservatively bounded by next function)
        self.aot_callees_missing: Set[int] = self._scan_compiled_chunk_missing_callees()

    def _scan_compiled_chunk_missing_callees(self) -> Set[int]:
        missing: Set[int] = set()
        for p in self.chunk_files:
            with open(p, "r", encoding="utf-8", errors="ignore") as f:
                txt = f.read()
            for m in SUB_CALL_RE.findall(txt):
                va = int(m, 16)
                if va not in self.aot_func_set and self.analyzer.in_text(va):
                    missing.add(va)
            for m in ITAIL_CONST_RE.findall(txt):
                va = int(m, 16)
                if va not in self.aot_func_set and self.analyzer.in_text(va):
                    missing.add(va)
        return missing

    def _enclosing_func(self, va: int) -> Tuple[Optional[int], Optional[int]]:
        idx = bisect.bisect_right(self.sorted_aot_funcs, va)
        prev_va = self.sorted_aot_funcs[idx - 1] if idx > 0 else None
        next_va = self.sorted_aot_funcs[idx] if idx < len(self.sorted_aot_funcs) else None
        return prev_va, next_va

    def _rva_bytes(self, rva: int, size: int) -> bytes:
        try:
            return self.pe.get_data(rva, size)
        except Exception:
            return b""

    def _read_cstring_at_va(self, va: int, max_len: int = 128) -> Optional[str]:
        rva = va - self.layout.image_base
        if rva < 0:
            return None
        data = self._rva_bytes(rva, max_len)
        if not data:
            return None
        nul = data.find(b"\x00")
        if nul <= 0:
            return None
        raw = data[:nul]
        if all(32 <= b < 127 for b in raw):
            return raw.decode("ascii")
        return None

    def _section_for_va(self, va: int) -> Optional[str]:
        for sec in self.layout.sections:
            if sec["va"] <= va < sec["va"] + sec["vsize"]:
                return sec["name"]
        return None

    def _extract_rtti_vtables(self) -> Dict[int, str]:
        """Find MSVC RTTI vtables in .rdata and return {method_va: mangled_class_name}."""
        methods: Dict[int, str] = {}
        rdata_secs = [s for s in self.layout.sections if s["name"] == ".rdata"]
        if not rdata_secs:
            return methods
        rdata = rdata_secs[0]
        rdata_va, rdata_end = rdata["va"], rdata["va"] + rdata["vsize"]
        img_base = self.layout.image_base

        # Index reloc pointers inside .rdata pointing into .rdata (potential COL pointers)
        col_cache: Dict[int, Optional[str]] = {}
        rdata_relocs = sorted(
            site for site in self.layout.reloc_sites if rdata_va <= site <= rdata_end - 4
        )
        for site in rdata_relocs:
            rva = site - img_base
            try:
                target = self.pe.get_dword_at_rva(rva)
            except Exception:
                continue
            if not (rdata_va <= target <= rdata_end - 20):
                continue
            # Check MSVC CompleteObjectLocator signature (x86 = 0)
            if target not in col_cache:
                col_rva = target - img_base
                col_bytes = self._rva_bytes(col_rva, 20)
                cls_name = None
                if len(col_bytes) == 20:
                    sig, _off, _cdoff, p_td, _p_chd = struct.unpack("<IIIII", col_bytes)
                    if sig == 0 and img_base < p_td < img_base + 0x04000000:
                        td_name = self._read_cstring_at_va(p_td + 8, 128)
                        if td_name and td_name.startswith(".?A"):
                            cls_name = td_name
                col_cache[target] = cls_name
            cls_name = col_cache[target]
            if not cls_name:
                continue
            # Vtable starts at site + 4; scan contiguous .text pointers
            slot_va = site + 4
            while slot_va <= rdata_end - 4:
                if slot_va not in self.layout.reloc_sites:
                    break
                m_va = self.pe.get_dword_at_rva(slot_va - img_base)
                if not self.analyzer.in_text(m_va):
                    break
                methods.setdefault(m_va, cls_name)
                slot_va += 4
        return methods

    def _extract_msvc_funcinfo_handlers(self) -> Set[int]:
        """Scan .rdata for MSVC EH FuncInfo (0x19930520 / 0x19930522) unwind & catch VAs."""
        handlers: Set[int] = set()
        img_base = self.layout.image_base
        for sec in self.layout.sections:
            if sec["name"] != ".rdata":
                continue
            data = self._rva_bytes(sec["va"] - img_base, sec["raw_size"])
            for magic_bytes in (b"\x20\x05\x93\x19", b"\x22\x05\x93\x19"):
                pos = 0
                while True:
                    idx = data.find(magic_bytes, pos)
                    if idx < 0:
                        break
                    pos = idx + 4
                    if idx % 4 != 0 or idx + 28 > len(data):
                        continue
                    magic, max_state, p_unwind, n_try, p_try, n_ip, p_ip = struct.unpack_from(
                        "<IiIiIiI", data, idx
                    )
                    if 0 < max_state <= 512 and p_unwind:
                        u_rva = p_unwind - img_base
                        u_bytes = self._rva_bytes(u_rva, max_state * 8)
                        for s in range(min(max_state, len(u_bytes) // 8)):
                            _prev, action_va = struct.unpack_from("<iI", u_bytes, s * 8)
                            if self.analyzer.in_text(action_va):
                                handlers.add(action_va)
                    if 0 < n_try <= 256 and p_try:
                        t_rva = p_try - img_base
                        t_bytes = self._rva_bytes(t_rva, n_try * 20)
                        for t in range(min(n_try, len(t_bytes) // 20)):
                            _tl, _th, _ch, n_h, p_h = struct.unpack_from("<iiiII", t_bytes, t * 20)
                            if 0 < n_h <= 32 and p_h:
                                h_rva = p_h - img_base
                                h_bytes = self._rva_bytes(h_rva, n_h * 16)
                                for h in range(min(n_h, len(h_bytes) // 16)):
                                    _adj, _ptd, _dc, catch_va = struct.unpack_from("<IIII", h_bytes, h * 16)
                                    if self.analyzer.in_text(catch_va):
                                        handlers.add(catch_va)
        return handlers

    def collect_all_candidates(self) -> Dict[int, CandidateEvidence]:
        """Run all multi-method PE discovery channels and merge evidence by VA."""
        cands: Dict[int, CandidateEvidence] = {}

        def get_cand(va: int) -> CandidateEvidence:
            ev = cands.get(va)
            if ev is None:
                ev = CandidateEvidence(va=va)
                cands[va] = ev
            return ev

        # Channel 1: Existing unified_census.json (if provided; dict or list)
        if self.census_path and os.path.exists(self.census_path):
            census = json.loads(open(self.census_path, "r", encoding="utf-8").read())
            raw_cands = census.get("candidates", {})
            cand_iter = raw_cands.values() if isinstance(raw_cands, dict) else raw_cands
            evidence_map = {
                "has_call": "census_call_direct",
                "has_jmp": "census_jmp_direct",
                "has_prologue": "census_prologue",
                "has_data_ptr": "census_data_pointer",
                "has_rtti": "census_rtti_vtable",
                "has_eh": "census_eh_funclet",
                "has_ghidra": "census_ghidra",
            }
            for item in cand_iter:
                va = int(item["va"], 16) if isinstance(item["va"], str) else int(item["va"])
                if not self.analyzer.in_text(va) or va in self.aot_func_set:
                    continue
                ev = get_cand(va)
                ev.channels.add("unified_census")
                ev.census_kind = item.get("category") or item.get("kind")
                ev_flags = item.get("evidence", {})
                for ek, ch_name in evidence_map.items():
                    if ev_flags.get(ek):
                        ev.channels.add(ch_name)
                if ev_flags.get("has_rtti"):
                    ev.is_rtti_vtable = True
                if ev_flags.get("has_eh"):
                    ev.is_eh_funclet = True
                if item.get("preceded_by_boundary"):
                    ev.preceded_by_boundary_hint = True

        # Channel 2: Compiled AOT chunks missing callees
        for va in self.aot_callees_missing:
            if va not in self.aot_func_set:
                get_cand(va).channels.add("aot_callee_scan")

        # Channel 3: PE TLS Callbacks & SafeSEH Table
        for va in self.layout.tls_callbacks:
            if self.analyzer.in_text(va) and va not in self.aot_func_set:
                ev = get_cand(va)
                ev.channels.add("pe_tls_callback")
                ev.is_tls = True
        for va in self.layout.se_handlers:
            if self.analyzer.in_text(va) and va not in self.aot_func_set:
                ev = get_cand(va)
                ev.channels.add("pe_safeseh")
                ev.is_safeseh = True

        # Channel 4: MSVC FuncInfo EH unwind/catch handlers
        for va in self._extract_msvc_funcinfo_handlers():
            if va not in self.aot_func_set:
                ev = get_cand(va)
                ev.channels.add("msvc_funcinfo_eh")
                ev.is_eh_funclet = True

        # Channel 5: RTTI Virtual Methods
        rtti_methods = self._extract_rtti_vtables()
        for va, cls_name in rtti_methods.items():
            if va not in self.aot_func_set:
                ev = get_cand(va)
                ev.channels.add("rtti_vtable")
                ev.is_rtti_vtable = True
                ev.rtti_class = cls_name

        # Detect `.rdata` switch jump tables (runs of >=3 contiguous `.rdata` reloc pointers into `.text`
        # not belonging to RTTI vtables and targeting non-boundary interior switch blocks).
        rdata_jt_sites: Set[int] = set()
        img_base = self.layout.image_base
        rdata_secs = [s for s in self.layout.sections if s["name"] == ".rdata"]
        if rdata_secs:
            rd = rdata_secs[0]
            rd_s, rd_e = rd["va"], rd["va"] + rd["vsize"]
            rd_sites = sorted(
                s for s in self.layout.reloc_sites
                if rd_s <= s <= rd_e - 4 and self.analyzer.in_text(self.pe.get_dword_at_rva(s - img_base))
            )
            idx = 0
            while idx < len(rd_sites):
                k = idx + 1
                while k < len(rd_sites) and rd_sites[k] == rd_sites[k - 1] + 4:
                    k += 1
                if k - idx >= 3:
                    run = rd_sites[idx:k]
                    tgts = [self.pe.get_dword_at_rva(s - img_base) for s in run]
                    # RTTI vtables have all methods registered in `rtti_methods`; switch tables span <= 32 KB and hit non-boundary targets
                    if not any(t in rtti_methods for t in tgts) and (max(tgts) - min(tgts)) < 0x10000:
                        has_non_boundary = any(
                            self.layout.text_bytes[t - self.layout.text_va - 1] not in (0xCC, 0x90, 0xC3)
                            for t in tgts
                            if t > self.layout.text_va
                        )
                        if has_non_boundary:
                            rdata_jt_sites.update(run)
                idx = k

        # Channel 6: PE .reloc pointers into .text (separating jump tables from code callbacks)
        text_va = self.layout.text_va
        for tgt, sites in self.layout.reloc_targets_into_text.items():
            if tgt in self.aot_func_set:
                continue
            ev = get_cand(tgt)
            non_jt = False
            from_jt = False
            for s in sites:
                if (self.analyzer.in_text(s) and self.state[s - text_va] == STATE_EMBEDDED_DATA) or (s in rdata_jt_sites):
                    from_jt = True
                else:
                    non_jt = True
                    sec = self._section_for_va(s)
                    if sec:
                        ev.reloc_sources.add(sec)
            if from_jt and not non_jt:
                ev.is_jump_table_target = True
                ev.channels.add("reloc_from_jump_table")
            else:
                ev.channels.add("reloc_pointer")

        # Channel 7: Direct call targets from existing AOT instructions + uncovered `.text` gap sweep
        md_fast = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        md_fast.detail = False
        text_va = self.layout.text_va
        text_bytes = self.layout.text_bytes
        text_vsize = self.layout.text_vsize
        state = self.state

        # 7a: Scan uncovered gaps with boundary-aware linear sweep
        i = 0
        while i < text_vsize:
            if state[i] != STATE_GAP:
                i += 1
                continue
            j = i + 1
            while j < text_vsize and state[j] == STATE_GAP:
                j += 1
            gap_va = text_va + i
            gap_sz = j - i
            # Record interval start as gap candidate if preceded by valid boundary
            prev_is_boundary = i == 0 or state[i - 1] in (STATE_PADDING, STATE_EMBEDDED_DATA, STATE_AOT)
            if prev_is_boundary and gap_sz >= 1:
                ev = get_cand(gap_va)
                ev.channels.add("gap_interval_start")
                if i == 0 or state[i - 1] in (STATE_PADDING, STATE_EMBEDDED_DATA) or (
                    i > 0 and text_bytes[i - 1] in (0xC3, 0xCC, 0x90)
                ):
                    ev.preceded_by_boundary_hint = True

            # Sweep instructions inside gap (only when gap >= 3 bytes) to find direct calls & sub-boundaries
            if gap_sz >= 3:
                cur_off = i
                prev_ended_flow = prev_is_boundary
                md_lite = md_fast.disasm_lite
                while cur_off < j:
                    va = text_va + cur_off
                    chunk = text_bytes[cur_off : min(cur_off + 15, j)]
                    insn_size = 0
                    insn_mnem = None
                    for _addr, isz, imnem, _iop in md_lite(chunk, va, count=1):
                        insn_size = isz
                        insn_mnem = imnem
                        break
                    if insn_size <= 0:
                        prev_ended_flow = False
                        cur_off += 1
                        continue
                    if prev_ended_flow and cur_off > i and va not in self.aot_func_set:
                        b0 = text_bytes[cur_off]
                        has_strong_prolog = (
                            text_bytes[cur_off : cur_off + 3] == b"\x55\x8B\xEC"
                            or text_bytes[cur_off : cur_off + 5] == b"\x8B\xFF\x55\x8B\xEC"
                            or text_bytes[cur_off : cur_off + 3] == b"\x6A\xFF\x68"
                            or (b0 in (0xE9, 0xFF) and va in cands)
                        )
                        if has_strong_prolog:
                            ev = get_cand(va)
                            ev.channels.add("gap_post_ret_prologue")
                            ev.preceded_by_boundary_hint = True
                    # Direct E8 call inside gap
                    if chunk[0] == 0xE8 and insn_size == 5:
                        rel = struct.unpack_from("<i", chunk, 1)[0]
                        tgt = (va + 5 + rel) & 0xFFFFFFFF
                        if self.analyzer.in_text(tgt) and tgt not in self.aot_func_set:
                            get_cand(tgt).channels.add("direct_call_in_gap")
                    prev_ended_flow = insn_mnem in ("ret", "retf", "jmp", "int3", "ud2")
                    cur_off += insn_size
            i = j

        # 7b: Fast byte scan for E8 rel32 inside AOT instruction positions
        for va in self.aot["insn_vas"]:
            off = va - text_va
            if off + 5 <= text_vsize and text_bytes[off] == 0xE8 and self.aot["insn_sizes"].get(va) == 5:
                rel = struct.unpack_from("<i", text_bytes, off + 1)[0]
                tgt = (va + 5 + rel) & 0xFFFFFFFF
                if self.analyzer.in_text(tgt) and tgt not in self.aot_func_set:
                    get_cand(tgt).channels.add("direct_call_from_aot")

        return cands

    def _has_msvc_prologue(self, code: bytes) -> bool:
        return (
            code[:3] == b"\x55\x8B\xEC"
            or code[:5] == b"\x8B\xFF\x55\x8B\xEC"
            or code[:3] == b"\x6A\xFF\x68"
            or (len(code) >= 8 and code[0] == 0x6A and code[2] == 0x68 and code[7] == 0xE8)
            or code[:2] in (b"\x83\xEC", b"\x81\xEC")
            or code[:3] == b"\x56\x8B\xF1"
            or code[:3] == b"\x53\x56\x57"
            or code[:2] == b"\x33\xC0" and len(code) >= 3 and code[2] in (0xC3, 0xC2)
            or (len(code) >= 6 and code[0] == 0xB8 and code[5] in (0xC3, 0xC2))
            or code[:2] == b"\x8B\x44"
        )

    def _check_boundary_before(self, va: int) -> bool:
        off = va - self.layout.text_va
        if off == 0:
            return True
        prev_st = self.state[off - 1]
        if prev_st in (STATE_PADDING, STATE_EMBEDDED_DATA):
            return True
        if prev_st == STATE_AOT:
            # Find previous AOT instruction ending at `va`
            for back in range(1, 16):
                pva = va - back
                if pva in self.aot_insn_set and pva + self.aot["insn_sizes"].get(pva, 0) == va:
                    pb = self.layout.text_bytes[pva - self.layout.text_va]
                    if pb in (0xC3, 0xC2, 0xCB, 0xCA, 0xE9, 0xEB, 0xCC, 0xFF):
                        return True
                    break
        b_prev = self.layout.text_bytes[off - 1]
        return b_prev in (0xCC, 0xC3)

    def classify_candidate(self, ev: CandidateEvidence) -> Dict:
        """Apply strict M07-D structural & conflict classification rules."""
        va = ev.va
        off = va - self.layout.text_va
        st = self.state[off]

        # Already compiled as top-level function
        if va in self.aot_func_set:
            return {
                "va": f"0x{va:08X}",
                "category": "ALREADY_AOT",
                "eligible": False,
                "reason": "Already present in compiled AOT function set",
                "channels": sorted(ev.channels),
            }

        # Check Padding / Embedded Data
        if st == STATE_PADDING:
            return {
                "va": f"0x{va:08X}",
                "category": "PADDING",
                "eligible": False,
                "reason": "Target lies inside verified int3/nop/tail padding",
                "channels": sorted(ev.channels),
            }
        if st == STATE_EMBEDDED_DATA:
            return {
                "va": f"0x{va:08X}",
                "category": "JUMP_TABLE_TARGET",
                "eligible": False,
                "reason": "Target lies inside verified .text embedded jump/data table",
                "channels": sorted(ev.channels),
            }

        # Check overlap with existing AOT instructions (mid-instruction vs instruction boundary)
        if st == STATE_AOT:
            prev_f, _ = self._enclosing_func(va)
            if va not in self.aot_insn_set:
                return {
                    "va": f"0x{va:08X}",
                    "category": "MID_INSTRUCTION",
                    "eligible": False,
                    "enclosing_func": f"0x{prev_f:08X}" if prev_f else None,
                    "reason": "Target lands inside the middle of a decoded AOT instruction",
                    "channels": sorted(ev.channels),
                }
            # On exact instruction boundary inside an existing lifted function!
            is_alt_evidence = (
                ev.census_kind == "ALTERNATIVE_ENTRY"
                or ev.is_eh_funclet
                or ev.is_safeseh
                or ev.is_tls
                or ev.is_rtti_vtable
                or "direct_call_from_aot" in ev.channels
                or "aot_callee_scan" in ev.channels
            )
            cat = "ALTERNATIVE_ENTRY" if is_alt_evidence else "INTERNAL_BLOCK"
            return {
                "va": f"0x{va:08X}",
                "category": cat,
                "eligible": False,
                "enclosing_func": f"0x{prev_f:08X}" if prev_f else None,
                "reason": f"Overlaps already-AOT-covered instructions of sub_{prev_f:08X}; quarantined (requires alias/internal check, never duplicated)",
                "channels": sorted(ev.channels),
            }

        # Now `st == STATE_GAP`. Decode instruction at `va`
        chunk = self.layout.text_bytes[off : min(off + 15, self.layout.text_vsize)]
        insn = None
        for ins in self.md.disasm(chunk, va, count=1):
            insn = ins
            break
        if insn is None or insn.mnemonic in ("int3", "ud2") or chunk[0] == 0x00:
            return {
                "va": f"0x{va:08X}",
                "category": "INVALID",
                "eligible": False,
                "reason": "Undecodable or trap/zero opcode at target VA",
                "channels": sorted(ev.channels),
            }

        # Verify instruction bytes do not cross into AOT/PADDING/DATA immediately
        end_off = min(off + insn.size, self.layout.text_vsize)
        if any(self.state[p] != STATE_GAP for p in range(off, end_off)):
            return {
                "va": f"0x{va:08X}",
                "category": "AMBIGUOUS",
                "eligible": False,
                "reason": "Leading instruction crosses into existing AOT/padding/data span",
                "channels": sorted(ev.channels),
            }

        # Check embedded data signature (4-byte reloc site right at VA pointing to .text)
        if va in self.layout.reloc_sites:
            return {
                "va": f"0x{va:08X}",
                "category": "DATA",
                "eligible": False,
                "reason": "VA itself is a PE relocation slot (embedded pointer data)",
                "channels": sorted(ev.channels),
            }

        preceded_boundary = ev.preceded_by_boundary_hint or self._check_boundary_before(va)
        has_prologue = self._has_msvc_prologue(chunk)

        # Thunk detection
        is_thunk = (
            (chunk[:2] == b"\xFF\x25")
            or (chunk[:2] == b"\xFF\x15" and len(chunk) >= 7 and chunk[6] in (0xC3, 0xC2))
            or (chunk[0] == 0xE9 and (preceded_boundary or bool(ev.channels - {"gap_interval_start"})))
        )

        # Reject verified switch/jump table case targets cleanly
        if ev.is_jump_table_target and not (
            {
                "aot_callee_scan",
                "direct_call_from_aot",
                "direct_call_in_gap",
                "census_call_direct",
                "pe_tls_callback",
                "pe_safeseh",
                "msvc_funcinfo_eh",
                "rtti_vtable",
            }
            & ev.channels
        ):
            return {
                "va": f"0x{va:08X}",
                "category": "JUMP_TABLE_TARGET",
                "eligible": False,
                "reason": "Target pointed to strictly by switch jump-table relocation slot",
                "channels": sorted(ev.channels),
            }

        # Strong positive evidence channels
        strong_xref = bool(
            {
                "aot_callee_scan",
                "direct_call_from_aot",
                "direct_call_in_gap",
                "census_call_direct",
                "pe_tls_callback",
                "pe_safeseh",
                "msvc_funcinfo_eh",
                "rtti_vtable",
                "reloc_pointer",
                "census_ghidra",
                "transitive_lifted_callee",
                "transitive_lifted_itail",
            }
            & ev.channels
        )

        # Reject weak uncorroborated single signals
        if not strong_xref and not (preceded_boundary and (has_prologue or is_thunk)):
            return {
                "va": f"0x{va:08X}",
                "category": "AMBIGUOUS",
                "eligible": False,
                "reason": "Uncorroborated gap candidate lacking boundary+prologue or cross-reference",
                "channels": sorted(ev.channels),
            }

        # Assign exact semantic category among ELIGIBLE_CLASSES
        if ev.is_safeseh:
            cat = "SEH_HANDLER"
        elif ev.is_eh_funclet or "census_eh_funclet" in ev.channels:
            cat = "SEH_FINALLY_FUNCLET"
        elif ev.is_rtti_vtable or "census_rtti_vtable" in ev.channels:
            cat = "VIRTUAL_METHOD"
        elif is_thunk or ev.census_kind == "THUNK_ALIAS":
            cat = "THUNK"
        elif ev.is_tls or "reloc_pointer" in ev.channels or "census_data_pointer" in ev.channels:
            cat = "CALLBACK"
        elif "transitive_lifted_itail" in ev.channels or (
            "census_jmp_direct" in ev.channels
            and not ("census_call_direct" in ev.channels or "direct_call_from_aot" in ev.channels)
        ):
            cat = "TAIL_CALL_TARGET"
        else:
            cat = "FUNCTION_ENTRY"

        return {
            "va": f"0x{va:08X}",
            "category": cat,
            "eligible": True,
            "preceded_by_boundary": preceded_boundary,
            "has_prologue": has_prologue,
            "rtti_class": ev.rtti_class,
            "channels": sorted(ev.channels),
            "reason": f"Verified {cat} outside AOT bytes ({insn.mnemonic} {insn.op_str})",
        }


def _extract_lifted_insns_and_callees(body: str, self_va: Optional[int] = None) -> Tuple[List[int], Set[int], Set[int]]:
    insns = [int(m, 16) for m in LIFT_INSN_RE.findall(body)]
    callees = {int(m, 16) for m in SUB_CALL_RE.findall(body)}
    itails = {int(m, 16) for m in ITAIL_CONST_RE.findall(body)}
    if self_va is not None:
        callees.discard(self_va)
        itails.discard(self_va)
    return insns, callees, itails


def _emit_grouped_batch_c(
    out_path: str,
    batch_idx: int,
    items: List[Dict],
) -> None:
    defined_names = {f"sub_{it['va']:08X}" for it in items}
    callee_names: Set[str] = set()
    for it in items:
        for cva in it["callees"]:
            callee_names.add(f"sub_{cva:08X}")
    all_protos = sorted(defined_names | callee_names)

    with open(out_path, "w", encoding="utf-8") as f:
        f.write(f"/* Auto-generated by SKYRECOM LE M07 ARE Full Binary Discovery (batch {batch_idx:04d}, {len(items)} functions) */\n")
        f.write("#define RECOMP_GENERATED_CODE\n")
        f.write('#include "recomp_types.h"\n')
        f.write('#include "recomp_funcs.h"\n')
        f.write("#include <math.h>\n#include <string.h>\n\n")
        for pname in all_protos:
            f.write(f"void {pname}(void);\n")
        f.write("\n")
        for it in items:
            f.write(it["body"])
            f.write("\n\n")


def run_full_discovery_and_convergence(
    pe_path: str = DEFAULT_PE_PATH,
    pilot_dir: str = DEFAULT_PILOT_DIR,
    campaign_dir: str = DEFAULT_CAMPAIGN_DIR,
    mass_obj_dir: str = DEFAULT_MASS_OBJ_DIR,
    audit_dir: str = DEFAULT_ARE_AUDIT_DIR,
    census_path: Optional[str] = DEFAULT_CENSUS_PATH,
    apply_aot: bool = False,
    batch_size: int = 80,
    max_rounds: int = 6,
    workers: int = 5,
) -> Dict:
    t0 = time.time()
    workers = min(max(1, int(workers)), 5)

    # Clean stale recomp_m07_*.c / recomp_m07_*.o only if starting a fresh full M07 discovery apply
    if apply_aot:
        for old_c in glob.glob(os.path.join(campaign_dir, "recomp_m07_*.c")):
            os.remove(old_c)
        for old_o in glob.glob(os.path.join(mass_obj_dir, "recomp_m07_*.o")):
            os.remove(old_o)

    engine = GenericPeDiscoveryEngine(
        pe_path=pe_path,
        pilot_dir=pilot_dir,
        campaign_dir=campaign_dir,
        mass_obj_dir=mass_obj_dir,
        audit_dir=audit_dir,
        census_path=census_path,
    )

    cands = engine.collect_all_candidates()
    classifications: Dict[int, Dict] = {}
    quarantine: Dict[int, Dict] = {}
    eligible_pool: Dict[int, Dict] = {}

    class_counts: Dict[str, int] = {}
    for va in sorted(cands):
        res = engine.classify_candidate(cands[va])
        classifications[va] = res
        cat = res["category"]
        class_counts[cat] = class_counts.get(cat, 0) + 1
        if res["eligible"]:
            eligible_pool[va] = res
        elif cat in QUARANTINE_CLASSES:
            quarantine[va] = res

    print(
        f"[M07-DISCOVERY] Collected {len(cands):,} unique candidates -> "
        f"{len(eligible_pool):,} eligible, {len(quarantine):,} quarantined | counts={class_counts}"
    )

    convergence_log: List[Dict] = []
    accepted_lifted: Dict[int, Dict] = {}

    if apply_aot and eligible_pool:
        lifter = WaveLifter(pe_path)
        all_known_entries = set(engine.aot_func_set) | set(eligible_pool.keys())
        queue: List[int] = sorted(eligible_pool.keys())
        attempted: Set[int] = set()

        for rnd in range(1, max_rounds + 1):
            round_targets = [va for va in queue if va not in attempted]
            if not round_targets:
                break
            attempted.update(round_targets)
            catalog_sorted = sorted(all_known_entries)

            rnd_lifted = 0
            rnd_overlap_quar = 0
            rnd_lift_err = 0
            new_callees: Dict[int, Set[str]] = {}

            for va in round_targets:
                try:
                    body, _addr, name, _ = lifter.lift_single_function(va, catalog_sorted)
                except Exception as exc:
                    rnd_lift_err += 1
                    quarantine[va] = {
                        "va": f"0x{va:08X}",
                        "category": "INVALID",
                        "eligible": False,
                        "reason": f"WaveLifter failure: {exc}",
                        "channels": eligible_pool.get(va, {}).get("channels", []),
                    }
                    continue

                insns, callees, itails = _extract_lifted_insns_and_callees(body, self_va=va)
                if not insns:
                    rnd_lift_err += 1
                    quarantine[va] = {
                        "va": f"0x{va:08X}",
                        "category": "INVALID",
                        "eligible": False,
                        "reason": "Lifted body contains zero instructions",
                        "channels": eligible_pool.get(va, {}).get("channels", []),
                    }
                    continue

                # Check overlap against M06 baseline AOT/PADDING/DATA bytes
                overlaps_m06 = False
                for iva in insns:
                    if not engine.analyzer.in_text(iva):
                        continue
                    ioff = iva - engine.layout.text_va
                    isz = engine.analyzer.decode_insn_size(iva) or 1
                    if any(
                        engine.state[p] != STATE_GAP
                        for p in range(ioff, min(ioff + isz, engine.layout.text_vsize))
                    ):
                        overlaps_m06 = True
                        break
                if overlaps_m06:
                    rnd_overlap_quar += 1
                    quarantine[va] = {
                        "va": f"0x{va:08X}",
                        "category": "ALTERNATIVE_ENTRY" if eligible_pool[va]["category"] in ("CALLBACK", "VIRTUAL_METHOD", "SEH_HANDLER", "SEH_FINALLY_FUNCLET") else "INTERNAL_BLOCK",
                        "eligible": False,
                        "reason": "Lifted instruction span overlaps baseline AOT/padding/data bytes",
                        "channels": eligible_pool[va]["channels"],
                        "byte_span": len(insns),
                    }
                    continue

                accepted_lifted[va] = {
                    "va": va,
                    "name": name,
                    "category": eligible_pool[va]["category"],
                    "channels": eligible_pool[va]["channels"],
                    "body": body,
                    "insns": insns,
                    "callees": callees,
                    "state": "STRUCTURALLY_VALIDATED",
                }
                rnd_lifted += 1
                for cva in callees:
                    can_revisit = cva not in quarantine or quarantine[cva].get("category") == "AMBIGUOUS"
                    if (
                        cva not in engine.aot_func_set
                        and cva not in accepted_lifted
                        and cva not in attempted
                        and can_revisit
                        and engine.analyzer.in_text(cva)
                    ):
                        new_callees[cva] = new_callees.get(cva, set()) | {"transitive_lifted_callee"}
                for tva in itails:
                    can_revisit = tva not in quarantine or quarantine[tva].get("category") == "AMBIGUOUS"
                    if (
                        tva not in engine.aot_func_set
                        and tva not in accepted_lifted
                        and tva not in attempted
                        and can_revisit
                        and engine.analyzer.in_text(tva)
                    ):
                        new_callees[tva] = new_callees.get(tva, set()) | {"transitive_lifted_itail"}

            # Classify newly discovered callees & tail targets for next round
            next_queue: List[int] = []
            for cva in sorted(new_callees):
                ev = cands.get(cva) or CandidateEvidence(va=cva)
                ev.channels.update(new_callees[cva])
                cres = engine.classify_candidate(ev)
                classifications[cva] = cres
                if cres["eligible"]:
                    quarantine.pop(cva, None)
                    eligible_pool[cva] = cres
                    all_known_entries.add(cva)
                    next_queue.append(cva)
                else:
                    quarantine[cva] = cres

            convergence_log.append({
                "round": rnd,
                "targets_attempted": len(round_targets),
                "lifted_ok": rnd_lifted,
                "overlap_quarantined": rnd_overlap_quar,
                "lift_errors": rnd_lift_err,
                "new_transitive_eligible": len(next_queue),
            })
            print(f"[M07-CONVERGENCE] Round {rnd}: {convergence_log[-1]}")
            queue = next_queue
            if not queue:
                break

        # Prune intra-batch instruction overlaps (stronger evidence wins; conflicting interior quarantined)
        def strength_key(va: int) -> Tuple[int, int, int]:
            cat = accepted_lifted[va]["category"]
            cat_prio = {
                "SEH_HANDLER": 6,
                "SEH_FINALLY_FUNCLET": 5,
                "VIRTUAL_METHOD": 4,
                "CALLBACK": 3,
                "FUNCTION_ENTRY": 2,
                "THUNK": 1,
                "TAIL_CALL_TARGET": 1,
            }.get(cat, 0)
            return (-cat_prio, -len(accepted_lifted[va]["channels"]), va)

        claimed_m07_bytes: Dict[int, int] = {}
        final_accepted: Dict[int, Dict] = {}
        for va in sorted(accepted_lifted.keys(), key=strength_key):
            it = accepted_lifted[va]
            conflict_owner = None
            for iva in it["insns"]:
                ioff = iva - engine.layout.text_va
                isz = engine.analyzer.decode_insn_size(iva) or 1
                for p in range(ioff, min(ioff + isz, engine.layout.text_vsize)):
                    if p in claimed_m07_bytes:
                        conflict_owner = claimed_m07_bytes[p]
                        break
                if conflict_owner is not None:
                    break
            if conflict_owner is not None:
                quarantine[va] = {
                    "va": f"0x{va:08X}",
                    "category": "INTERNAL_BLOCK",
                    "eligible": False,
                    "enclosing_func": f"0x{conflict_owner:08X}",
                    "reason": f"Overlaps newly discovered M07 function sub_{conflict_owner:08X}",
                    "channels": it["channels"],
                }
                continue
            for iva in it["insns"]:
                ioff = iva - engine.layout.text_va
                isz = engine.analyzer.decode_insn_size(iva) or 1
                for p in range(ioff, min(ioff + isz, engine.layout.text_vsize)):
                    claimed_m07_bytes[p] = va
            final_accepted[va] = it

        # Enforce transitive callee closure for --no-undefined link safety:
        # iteratively remove any function calling a `sub_XXXXXXXX` not in (aot_func_set | final_accepted)
        changed = True
        while changed:
            changed = False
            available = engine.aot_func_set | set(final_accepted.keys())
            drop_vas = []
            for va, it in final_accepted.items():
                missing_c = [c for c in it["callees"] if c not in available]
                if missing_c:
                    drop_vas.append((va, missing_c))
            if drop_vas:
                changed = True
                for va, missing_c in drop_vas:
                    it = final_accepted.pop(va)
                    quarantine[va] = {
                        "va": f"0x{va:08X}",
                        "category": "UNRESOLVED",
                        "eligible": False,
                        "reason": f"Depends on quarantined/uncompiled callee(s): {[f'0x{x:08X}' for x in missing_c[:5]]}",
                        "channels": it["channels"],
                    }

        accepted_lifted = final_accepted

        # Emit grouped batches `recomp_m07_0001.c`, ...
        sorted_vas = sorted(accepted_lifted.keys())
        batch_files: List[str] = []
        for idx in range(0, len(sorted_vas), batch_size):
            b_idx = (idx // batch_size) + 1
            chunk_items = [accepted_lifted[va] for va in sorted_vas[idx : idx + batch_size]]
            out_c = os.path.join(campaign_dir, f"recomp_m07_{b_idx:04d}.c")
            _emit_grouped_batch_c(out_c, b_idx, chunk_items)
            batch_files.append(out_c)

        # Compile via canonical mass_production_factory.py (strict <=5 workers)
        if batch_files:
            print(f"[M07-AOT] Emitted {len(batch_files)} grouped files ({len(sorted_vas):,} functions). Compiling via mass_production_factory...")
            res = subprocess.run(
                [sys.executable, DEFAULT_FACTORY_SCRIPT, "--rebuild-stale", "--workers", str(workers)],
                capture_output=True,
                text=True,
                timeout=3600,
            )
            print(res.stdout[-1500:] if len(res.stdout) > 1500 else res.stdout)
            if res.returncode != 0:
                print(res.stderr[-1500:])
                # Isolate any failing function in unbuilt batch(es) into quarantine and re-emit
                import mass_production_factory as mpf
                mpf.build_or_get_pch()
                bad_vas: List[int] = []
                for idx in range(0, len(sorted_vas), batch_size):
                    b_idx = (idx // batch_size) + 1
                    bf = os.path.join(campaign_dir, f"recomp_m07_{b_idx:04d}.c")
                    obj = os.path.join(mass_obj_dir, f"recomp_m07_{b_idx:04d}.o")
                    if os.path.exists(obj):
                        continue
                    chunk_items = [accepted_lifted[va] for va in sorted_vas[idx : idx + batch_size]]
                    for it in chunk_items:
                        tmp_c = os.path.join(audit_dir, f"_tmp_m07_probe_{it['va']:08X}.c")
                        tmp_o = os.path.join(audit_dir, f"_tmp_m07_probe_{it['va']:08X}.o")
                        _emit_grouped_batch_c(tmp_c, 0, [it])
                        rc = subprocess.run(mpf.get_clang_cmd(tmp_c, tmp_o, use_pch=True), capture_output=True, text=True)
                        for tf in (tmp_c, tmp_o):
                            if os.path.exists(tf):
                                os.remove(tf)
                        if rc.returncode != 0:
                            bad_vas.append(it["va"])
                            quarantine[it["va"]] = {
                                "va": f"0x{it['va']:08X}",
                                "category": "INVALID",
                                "eligible": False,
                                "reason": f"Clang compile failure: {rc.stderr.strip()[:240]}",
                                "channels": it["channels"],
                            }
                if not bad_vas:
                    raise RuntimeError("Factory compilation failed without identifiable batch failure")
                for bva in bad_vas:
                    accepted_lifted.pop(bva, None)
                # Re-run --no-undefined callee closure after removing Clang failures
                changed = True
                while changed:
                    changed = False
                    available = engine.aot_func_set | set(accepted_lifted.keys())
                    drop_vas = [
                        (va, [c for c in it["callees"] if c not in available])
                        for va, it in accepted_lifted.items()
                        if any(c not in available for c in it["callees"])
                    ]
                    if drop_vas:
                        changed = True
                        for va, missing_c in drop_vas:
                            it = accepted_lifted.pop(va)
                            quarantine[va] = {
                                "va": f"0x{va:08X}",
                                "category": "UNRESOLVED",
                                "eligible": False,
                                "reason": f"Callee removed after Clang failure: {[f'0x{x:08X}' for x in missing_c[:5]]}",
                                "channels": it["channels"],
                            }
                for old_c in glob.glob(os.path.join(campaign_dir, "recomp_m07_*.c")):
                    os.remove(old_c)
                for old_o in glob.glob(os.path.join(mass_obj_dir, "recomp_m07_*.o")):
                    os.remove(old_o)
                sorted_vas = sorted(accepted_lifted.keys())
                for idx in range(0, len(sorted_vas), batch_size):
                    b_idx = (idx // batch_size) + 1
                    chunk_items = [accepted_lifted[va] for va in sorted_vas[idx : idx + batch_size]]
                    _emit_grouped_batch_c(os.path.join(campaign_dir, f"recomp_m07_{b_idx:04d}.c"), b_idx, chunk_items)
                if sorted_vas:
                    res2 = subprocess.run(
                        [sys.executable, DEFAULT_FACTORY_SCRIPT, "--rebuild-stale", "--workers", str(workers)],
                        capture_output=True,
                        text=True,
                        timeout=3600,
                    )
                    print(res2.stdout[-1500:] if len(res2.stdout) > 1500 else res2.stdout)
                    if res2.returncode != 0:
                        raise RuntimeError(f"Factory compilation failed after quarantine retry: {res2.stderr[-500:]}")

        for it in accepted_lifted.values():
            it["state"] = "AOT_COMPILED"

    # Persist canonical artifacts
    quar_list = [quarantine[va] for va in sorted(quarantine)]
    quar_counts: Dict[str, int] = {}
    for q in quar_list:
        quar_counts[q["category"]] = quar_counts.get(q["category"], 0) + 1

    with open(os.path.join(audit_dir, "m07_quarantine.json"), "w", encoding="utf-8") as f:
        json.dump(
            {
                "schema_version": "m07_quarantine_v1",
                "generated_at_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
                "pe_sha256": sha256_file(pe_path),
                "total_quarantined": len(quar_list),
                "category_counts": quar_counts,
                "entries": quar_list,
            },
            f,
            indent=2,
        )

    manifest_entries = []
    for va in sorted(accepted_lifted):
        it = accepted_lifted[va]
        manifest_entries.append({
            "va": f"0x{va:08X}",
            "name": it["name"],
            "category": it["category"],
            "channels": it["channels"],
            "state": it["state"],
            "aot_compiled": it["state"] == "AOT_COMPILED",
            "insn_count": len(it["insns"]),
            "byte_span": sum((engine.analyzer.decode_insn_size(x) or 1) for x in it["insns"]),
        })

    manifest = {
        "schema_version": "m07_discovery_manifest_v1",
        "generated_at_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "pe_sha256": sha256_file(pe_path),
        "apply_aot": apply_aot,
        "elapsed_sec": round(time.time() - t0, 3),
        "summary": {
            "total_candidates_analyzed": len(cands),
            "initial_class_counts": class_counts,
            "initial_eligible_count": len(eligible_pool),
            "aot_compiled_new_functions": len(accepted_lifted),
            "quarantined_total": len(quar_list),
            "quarantine_counts": quar_counts,
        },
        "convergence_rounds": convergence_log,
        "recovered_functions": manifest_entries,
    }
    with open(os.path.join(audit_dir, "m07_discovery_manifest.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)

    return manifest


def main() -> int:
    ap = argparse.ArgumentParser(description="SKYRECOM LE Generic Full-Binary ARE Discovery & Convergence")
    ap.add_argument("--apply", action="store_true", help="Lift eligible candidates, emit grouped C batches, and compile via factory")
    ap.add_argument("--pe", default=DEFAULT_PE_PATH)
    ap.add_argument("--audit-dir", default=DEFAULT_ARE_AUDIT_DIR)
    ap.add_argument("--batch-size", type=int, default=80)
    ap.add_argument("--max-rounds", type=int, default=6)
    ap.add_argument("--workers", type=int, default=5)
    args = ap.parse_args()

    manifest = run_full_discovery_and_convergence(
        pe_path=args.pe,
        audit_dir=args.audit_dir,
        apply_aot=args.apply,
        batch_size=args.batch_size,
        max_rounds=args.max_rounds,
        workers=args.workers,
    )
    print(json.dumps(manifest["summary"], indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
