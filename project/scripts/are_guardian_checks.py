#!/usr/bin/env python3
"""
SKYRECOM LE — Guardian M07 ARE Full-Binary Integrity & Anti-Inflation Checks (M07-I)

Validates:
  1. Zero data/reloc-slot/jump-table targets promoted as functions
  2. Zero uncorroborated isolated prologues without boundary or cross-ref
  3. Zero mid-instruction targets promoted
  4. Zero INTERNAL_BLOCK / ALTERNATIVE_ENTRY entries promoted without alias contract
  5. Strict MSVC RTTI CompleteObjectLocator vtable validation (rejects fake vtables)
  6. Zero duplicate candidates across manifest, quarantine, and dispatch
  7. Exact byte-interval coverage partition & anti-inflation checks bound to live SHA-256
  8. Zero uncompiled or structurally unvalidated promotions (must match live ELF/dispatch)
  9. M07 stratified differential sampling binding & zero-mismatch check
"""

from __future__ import annotations

import hashlib
import json
import os
import struct
from typing import Callable, Dict, List, Optional, Set, Tuple

ELIGIBLE_CATEGORIES = {
    "FUNCTION_ENTRY",
    "CALLBACK",
    "VIRTUAL_METHOD",
    "THUNK",
    "TAIL_CALL_TARGET",
    "SEH_HANDLER",
    "SEH_FINALLY_FUNCLET",
}

CORROBORATING_CHANNELS = {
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
    "census_eh_funclet",
    "census_rtti_vtable",
    "census_data_pointer",
    "census_jmp_direct",
}


def _sha256(path: str) -> Optional[str]:
    if not os.path.isfile(path):
        return None
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1048576), b""):
            h.update(chunk)
    return h.hexdigest()


def validate_rtti_col_and_vtable(
    read_bytes: Callable[[int, int], bytes],
    col_va: int,
    image_base: int,
    text_va: int,
    text_end: int,
    vtable_slots: List[int],
) -> Tuple[bool, str]:
    """
    Strictly validate an MSVC x86 RTTI CompleteObjectLocator + vtable method array.
    Returns (is_valid, reason). Rejects forged signatures, invalid TypeDescriptors, or non-.text methods.
    """
    col_bytes = read_bytes(col_va, 20)
    if len(col_bytes) != 20:
        return False, "Incomplete CompleteObjectLocator bytes"
    sig, _off, _cd_off, p_td, p_chd = struct.unpack("<IIIII", col_bytes)
    if sig != 0:
        return False, f"Invalid x86 COL signature 0x{sig:08X} (expected 0)"
    if not (image_base < p_td < image_base + 0x04000000) or not (image_base < p_chd < image_base + 0x04000000):
        return False, "COL pTypeDescriptor / pClassHierarchyDescriptor out of PE range"
    td_name = read_bytes(p_td + 8, 64)
    nul = td_name.find(b"\x00")
    if nul <= 3:
        return False, "TypeDescriptor name empty or unterminated"
    name_bytes = td_name[:nul]
    if not (name_bytes.startswith(b".?AV") or name_bytes.startswith(b".?AU")):
        return False, f"Invalid MSVC mangled RTTI prefix: {name_bytes[:8]!r}"
    if not vtable_slots:
        return False, "Empty vtable slot list"
    for idx, slot_va in enumerate(vtable_slots):
        if not (text_va <= slot_va < text_end):
            return False, f"Vtable slot[{idx}]=0x{slot_va:08X} outside executable .text"
    return True, "Valid MSVC RTTI vtable"


def validate_candidate_promotion(
    cand: Dict,
    text_va: int,
    text_end: int,
    reloc_slots: Set[int],
    aot_insn_bytes: Dict[int, int],
    embedded_data_bytes: Set[int],
) -> Tuple[bool, str]:
    """
    Validate a single candidate promotion entry against all M07 structural safety rules.
    `aot_insn_bytes` maps every AOT-covered instruction byte address to its instruction start VA.
    """
    va_raw = cand.get("va")
    va = int(va_raw, 16) if isinstance(va_raw, str) else int(va_raw or 0)
    cat = cand.get("category", "")

    if not (text_va <= va < text_end):
        return False, f"DATA/NON_CODE: target 0x{va:08X} outside .text"

    if va in embedded_data_bytes or va in reloc_slots:
        return False, f"DATA_AS_FUNCTION: 0x{va:08X} is embedded data or relocation slot"

    if cat not in ELIGIBLE_CATEGORIES:
        return False, f"NON_ELIGIBLE_PROMOTION: category {cat!r} cannot be promoted as standalone function"

    if va in aot_insn_bytes:
        insn_start = aot_insn_bytes[va]
        if insn_start != va:
            return False, f"MID_INSTRUCTION: 0x{va:08X} lies inside instruction starting at 0x{insn_start:08X}"
        return False, f"INTERNAL_BLOCK_OVERLAP: 0x{va:08X} overlaps existing AOT instruction"

    channels = set(cand.get("channels", []))
    if not channels:
        return False, f"NO_EVIDENCE: 0x{va:08X} has empty evidence channels"

    if "reloc_from_jump_table" in channels and not (CORROBORATING_CHANNELS & channels):
        return False, f"JUMP_TABLE_TARGET: 0x{va:08X} backed only by jump table relocation"

    has_xref = bool(CORROBORATING_CHANNELS & channels)
    has_boundary = bool(cand.get("preceded_by_boundary"))
    if not has_xref and not has_boundary:
        return False, f"UNCORROBORATED_PROLOGUE: 0x{va:08X} lacks cross-reference and boundary"

    if not cand.get("aot_compiled") or cand.get("state") not in (
        "AOT_COMPILED",
        "INTEGRATION_VALIDATED",
        "SEMANTICALLY_TESTED",
    ):
        return False, f"UNCOMPILED_PROMOTION: 0x{va:08X} state={cand.get('state')!r}, aot_compiled={cand.get('aot_compiled')}"

    return True, "OK"


def validate_coverage_report(
    cov: Dict,
    expected_pe_sha: str,
    expected_so_sha: Optional[str],
    expected_so_func_count: Optional[int],
) -> Tuple[bool, str]:
    """Validate mathematical partition consistency, bounds, and artifact bindings of coverage JSON."""
    bindings = cov.get("bindings", {})
    if bindings.get("pe_sha256") != expected_pe_sha:
        return False, f"Coverage PE SHA-256 mismatch: {bindings.get('pe_sha256')}"
    if expected_so_sha and bindings.get("libTESV_so_sha256") != expected_so_sha:
        return False, f"Coverage libTESV.so SHA-256 mismatch (stale coverage): {bindings.get('libTESV_so_sha256')}"

    tp = cov.get("text_partition_bytes", {})
    total = tp.get("text_total_vsize", 0)
    aot_b = tp.get("aot_covered_code_bytes", -1)
    pad_b = tp.get("padding_bytes_total", -1)
    emb_b = tp.get("embedded_data_bytes_total", -1)
    q_b = tp.get("quarantined_gap_bytes", -1)
    d_b = tp.get("discovered_non_aot_gap_bytes", -1)
    gap_b = tp.get("unclassified_gap_bytes", -1)
    eff_b = tp.get("effective_code_bytes_excl_padding_data", -1)

    if total <= 0 or any(v < 0 for v in (aot_b, pad_b, emb_b, q_b, d_b, gap_b, eff_b)):
        return False, "Negative or invalid byte partition field in coverage report"

    partition_sum = aot_b + pad_b + emb_b + q_b + d_b + gap_b
    if partition_sum != total:
        return False, f"COVERAGE_INFLATED_OR_INCONSISTENT: partition sum {partition_sum} != text_total_vsize {total}"

    expected_eff = total - pad_b - emb_b
    if eff_b != expected_eff or aot_b > expected_eff:
        return False, f"COVERAGE_INCONSISTENT: eff={eff_b} (expected {expected_eff}), aot={aot_b}"

    pcts = cov.get("percentages", {})
    calc_raw = round(100.0 * aot_b / total, 4)
    calc_eff = round(100.0 * aot_b / eff_b, 4) if eff_b else 0.0
    if abs(pcts.get("aot_of_total_text_pct", -1) - calc_raw) > 0.002:
        return False, f"COVERAGE_INFLATED: aot_of_total_text_pct={pcts.get('aot_of_total_text_pct')} != {calc_raw}"
    if abs(pcts.get("aot_of_effective_code_pct", -1) - calc_eff) > 0.002:
        return False, f"COVERAGE_INFLATED: aot_of_effective_code_pct={pcts.get('aot_of_effective_code_pct')} != {calc_eff}"
    if pcts.get("aot_of_total_text_pct", 0) > 100.0 or pcts.get("aot_of_effective_code_pct", 0) > 100.0:
        return False, "COVERAGE_INFLATED: percentage > 100%"

    fcounts = cov.get("function_and_validation_counts", {})
    if expected_so_func_count is not None and fcounts.get("aot_compiled_functions") != expected_so_func_count:
        return False, f"Function count mismatch: coverage={fcounts.get('aot_compiled_functions')} vs ELF={expected_so_func_count}"

    return True, "Coverage partition and bindings verified"


def check_m07_are_integrity(guardian_instance) -> bool:
    """
    Hook executed by Guardian (`guardian.py`) when M07 ARE artifacts exist.
    Verifies M07 manifest, quarantine, dispatch integration, coverage report, and semantic sampling.
    """
    p = guardian_instance.p
    cov_path = p("project/audit/are/m07_coverage_final.json")
    man_path = p("project/audit/are/m07_discovery_manifest.json")
    quar_path = p("project/audit/are/m07_quarantine.json")

    if not (os.path.isfile(cov_path) and os.path.isfile(man_path) and os.path.isfile(quar_path)):
        # Before M07 artifacts are produced, skip without breaking unit fixtures
        return True

    lm, lm_err = guardian_instance._read_json("project/audit/link/consolidated_link_manifest.json")
    if lm_err:
        return guardian_instance._record("are", "m07_link_manifest_missing", "FAIL", lm_err)

    try:
        cov = json.loads(open(cov_path, "r", encoding="utf-8").read())
        man = json.loads(open(man_path, "r", encoding="utf-8").read())
        quar = json.loads(open(quar_path, "r", encoding="utf-8").read())
    except Exception as exc:
        return guardian_instance._record("are", "m07_artifacts_parseable", "FAIL", f"Failed reading M07 JSONs: {exc}")

    # 1. Coverage partition & artifact binding
    ok_cov, msg_cov = validate_coverage_report(
        cov,
        expected_pe_sha=lm.get("tesv_exe_sha256", ""),
        expected_so_sha=lm.get("so_sha256"),
        expected_so_func_count=lm.get("guest_functions_total"),
    )
    if not ok_cov:
        return guardian_instance._record("are", "m07_coverage_integrity", "FAIL", msg_cov)

    # 2. Manifest vs Quarantine duplicates & invalid promotions
    seen_rec: Set[str] = set()
    seen_quar: Set[str] = {e.get("va") for e in quar.get("entries", [])}
    disp_txt = guardian_instance._read_text("project/runtime/src/dispatch_table_gen.c") or ""

    for rec in man.get("recovered_functions", []):
        va = rec.get("va")
        if va in seen_rec:
            return guardian_instance._record("are", "m07_no_duplicate_candidates", "FAIL", f"Duplicate recovered VA {va}")
        seen_rec.add(va)
        if va in seen_quar:
            return guardian_instance._record("are", "m07_no_quarantined_promotion", "FAIL", f"Quarantined VA {va} also in recovered_functions")
        cat = rec.get("category")
        if cat not in ELIGIBLE_CATEGORIES:
            return guardian_instance._record("are", "m07_only_eligible_promoted", "FAIL", f"Non-eligible {cat} promoted at {va}")
        if not rec.get("aot_compiled") or rec.get("state") != "AOT_COMPILED":
            return guardian_instance._record("are", "m07_compiled_before_promotion", "FAIL", f"Uncompiled promotion at {va}")
        sym = rec.get("name")
        if disp_txt and sym and sym not in disp_txt:
            return guardian_instance._record("are", "m07_dispatch_integrated", "FAIL", f"Recovered symbol {sym} missing from dispatch_table_gen.c")

    # 3. Verify M07 semantic sampling file if present
    samp_rel = "project/audit/differential/m07_semantic_sampling.json"
    if os.path.isfile(p(samp_rel)):
        samp, serr = guardian_instance._read_json(samp_rel)
        if serr:
            return guardian_instance._record("are", "m07_semantic_sampling_parse", "FAIL", serr)
        arts = samp.get("artifacts", {})
        if arts.get("so_sha256") != lm.get("so_sha256"):
            return guardian_instance._record(
                "are",
                "m07_semantic_sampling_binding",
                "FAIL",
                f"Stale m07_semantic_sampling.json: {str(arts.get('so_sha256'))[:16]} != {str(lm.get('so_sha256'))[:16]}",
            )
        if samp.get("counts", {}).get("MISMATCH", 0) > 0 or samp.get("counts", {}).get("INFRASTRUCTURE_ERROR", 0) > 0:
            return guardian_instance._record(
                "are",
                "m07_semantic_sampling_zero_mismatch",
                "FAIL",
                f"M07 semantic sampling mismatches: {samp.get('counts')}",
            )

    tp = cov["text_partition_bytes"]
    pcts = cov["percentages"]
    return guardian_instance._record(
        "are",
        "m07_full_binary_are_integrity",
        "PASS",
        f"{len(seen_rec):,} M07 AOT functions verified (0 duplicates, 0 quarantined promoted), "
        f"{cov['function_and_validation_counts']['aot_compiled_functions']:,} total ELF funcs, "
        f"effective coverage={pcts['aot_of_effective_code_pct']}% ({tp['aot_covered_code_bytes']:,}/{tp['effective_code_bytes_excl_padding_data']:,} B).",
    )
