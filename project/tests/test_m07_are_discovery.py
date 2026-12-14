#!/usr/bin/env python3
"""
SKYRECOM LE — M07 ARE Full-Binary Discovery Positive & Negative Control Suite (M07-I)

Tests all 8 mandatory Guardian violation detectors + positive controls against real & fixture data:
  1. Data / reloc slot / jump table classified as function -> REJECTED
  2. Uncorroborated isolated prologue -> REJECTED
  3. Mid-instruction target -> REJECTED
  4. Internal block / alternative entry promoted -> REJECTED
  5. Fake RTTI CompleteObjectLocator / non-.text vtable -> REJECTED (+ valid positive PASS)
  6. Duplicate candidate across manifest / quarantine -> REJECTED
  7. Coverage inflated or inconsistent / stale SHA-256 -> REJECTED
  8. Uncompiled or unintegrated promotion -> REJECTED
  9. Positive live M07 workspace integrity check -> PASS
"""

from __future__ import annotations

import json
import os
import shutil
import sys
import tempfile

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
PROJECT_ROOT = os.path.abspath(os.path.join(SCRIPT_DIR, "..", ".."))
SCRIPTS_PATH = os.path.join(PROJECT_ROOT, "project", "scripts")
if SCRIPTS_PATH not in sys.path:
    sys.path.insert(0, SCRIPTS_PATH)

import are_guardian_checks as agc  # noqa: E402
from guardian import Guardian  # noqa: E402

PASSED = 0
FAILED = 0


def check(name: str, cond: bool, detail: str = "") -> None:
    global PASSED, FAILED
    if cond:
        PASSED += 1
        print(f"  [PASS] {name}" + (f": {detail}" if detail else ""))
    else:
        FAILED += 1
        print(f"  [FAIL] {name}" + (f": {detail}" if detail else ""))


def _make_m07_fixture_root(tmp: str) -> str:
    """Create minimal valid Guardian + M07 fixture workspace inside `tmp`."""
    for rel in (
        "The Elder Scrolls V Skyrim - Legendary Edition",
        "project/recomp/link",
        "project/recomp/cache",
        "project/recomp/objects/mass",
        "project/recomp/generated/campaign",
        "project/runtime/include/recomp_override",
        "project/runtime/src",
        "project/audit/link",
        "project/audit/aot_objects",
        "project/audit/runtime",
        "project/audit/differential",
        "project/audit/are",
    ):
        os.makedirs(os.path.join(tmp, rel), exist_ok=True)

    so_sha = "b242e70d14a574d9b3e29fc4f4b1408a86655607d879a908a81b1172ac740941"
    pe_sha = "d97eb0cc0ceef0923d2234d42b382c0d033853356528b271bc043542b1f5e605"

    with open(os.path.join(tmp, "project/audit/link/consolidated_link_manifest.json"), "w") as f:
        json.dump(
            {
                "so_sha256": so_sha,
                "tesv_exe_sha256": pe_sha,
                "guest_functions_total": 82683,
                "has_textrel": False,
                "page_size_16kb_aligned": True,
                "link_return_code": 0,
            },
            f,
        )

    with open(os.path.join(tmp, "project/runtime/src/dispatch_table_gen.c"), "w") as f:
        f.write("void sub_0040A490(void);\nvoid sub_00421C10(void);\n")

    with open(os.path.join(tmp, "project/audit/are/m07_coverage_final.json"), "w") as f:
        json.dump(
            {
                "bindings": {"pe_sha256": pe_sha, "libTESV_so_sha256": so_sha},
                "text_partition_bytes": {
                    "text_total_vsize": 1000,
                    "aot_covered_code_bytes": 900,
                    "padding_bytes_total": 50,
                    "embedded_data_bytes_total": 20,
                    "quarantined_gap_bytes": 10,
                    "discovered_non_aot_gap_bytes": 0,
                    "unclassified_gap_bytes": 20,
                    "effective_code_bytes_excl_padding_data": 930,
                },
                "percentages": {
                    "aot_of_total_text_pct": 90.0,
                    "aot_of_effective_code_pct": 96.7742,
                },
                "function_and_validation_counts": {"aot_compiled_functions": 82683},
            },
            f,
        )

    with open(os.path.join(tmp, "project/audit/are/m07_discovery_manifest.json"), "w") as f:
        json.dump(
            {
                "recovered_functions": [
                    {
                        "va": "0x0040A490",
                        "name": "sub_0040A490",
                        "category": "CALLBACK",
                        "channels": ["reloc_pointer"],
                        "state": "AOT_COMPILED",
                        "aot_compiled": True,
                    }
                ]
            },
            f,
        )

    with open(os.path.join(tmp, "project/audit/are/m07_quarantine.json"), "w") as f:
        json.dump({"entries": [{"va": "0x0043D240", "category": "JUMP_TABLE_TARGET"}]}, f)

    return tmp


def run_all_tests() -> int:
    print("=" * 78)
    print("  SKYRECOM LE — M07 ARE DISCOVERY NEGATIVE & POSITIVE TEST SUITE (M07-I)")
    print("=" * 78)

    text_va = 0x00401000
    text_end = 0x0106A31A
    reloc_slots = {0x0043D2F4}
    aot_insn_bytes = {0x00401000: 0x00401000, 0x00401001: 0x00401000, 0x00401002: 0x00401000}
    embedded_data = {0x0043D2F4, 0x0043D2F5, 0x0043D2F6, 0x0043D2F7}

    # 1. Negative: data / non-.text / reloc slot / jump-table target classified as function
    ok1a, r1a = agc.validate_candidate_promotion(
        {"va": "0x0106B000", "category": "FUNCTION_ENTRY", "channels": ["reloc_pointer"], "state": "AOT_COMPILED", "aot_compiled": True},
        text_va, text_end, reloc_slots, aot_insn_bytes, embedded_data,
    )
    ok1b, r1b = agc.validate_candidate_promotion(
        {"va": "0x0043D2F4", "category": "CALLBACK", "channels": ["reloc_pointer"], "state": "AOT_COMPILED", "aot_compiled": True},
        text_va, text_end, reloc_slots, aot_insn_bytes, embedded_data,
    )
    ok1c, r1c = agc.validate_candidate_promotion(
        {"va": "0x0043D2E7", "category": "CALLBACK", "channels": ["reloc_from_jump_table"], "state": "AOT_COMPILED", "aot_compiled": True},
        text_va, text_end, reloc_slots, aot_insn_bytes, embedded_data,
    )
    check("NEG-1 Data/reloc/jump-table rejected", (not ok1a) and (not ok1b) and (not ok1c), f"{r1a} | {r1b} | {r1c}")

    # 2. Negative: uncorroborated isolated prologue
    ok2, r2 = agc.validate_candidate_promotion(
        {"va": "0x00405000", "category": "FUNCTION_ENTRY", "channels": ["gap_interval_start"], "preceded_by_boundary": False, "state": "AOT_COMPILED", "aot_compiled": True},
        text_va, text_end, reloc_slots, aot_insn_bytes, embedded_data,
    )
    check("NEG-2 Uncorroborated isolated prologue rejected", not ok2, r2)

    # 3. Negative: mid-instruction target
    ok3, r3 = agc.validate_candidate_promotion(
        {"va": "0x00401001", "category": "FUNCTION_ENTRY", "channels": ["direct_call_from_aot"], "state": "AOT_COMPILED", "aot_compiled": True},
        text_va, text_end, reloc_slots, aot_insn_bytes, embedded_data,
    )
    check("NEG-3 Mid-instruction target rejected", (not ok3) and "MID_INSTRUCTION" in r3, r3)

    # 4. Negative: internal block / alternative entry promoted blindly
    ok4a, r4a = agc.validate_candidate_promotion(
        {"va": "0x00405010", "category": "INTERNAL_BLOCK", "channels": ["census_jmp_direct"], "state": "AOT_COMPILED", "aot_compiled": True},
        text_va, text_end, reloc_slots, aot_insn_bytes, embedded_data,
    )
    ok4b, r4b = agc.validate_candidate_promotion(
        {"va": "0x00401000", "category": "FUNCTION_ENTRY", "channels": ["direct_call_from_aot"], "state": "AOT_COMPILED", "aot_compiled": True},
        text_va, text_end, reloc_slots, aot_insn_bytes, embedded_data,
    )
    check("NEG-4 Internal block & AOT overlap rejected", (not ok4a) and (not ok4b), f"{r4a} | {r4b}")

    # 5. Fake RTTI vtable rejected + Valid RTTI vtable accepted
    mem_fake = {
        0x01100000: b"\x01\x00\x00\x00" + b"\x00" * 8 + b"\x00\x00\x20\x01" + b"\x00\x00\x25\x01",  # sig=1 (bad)
        0x01100040: b"\x00\x00\x00\x00" + b"\x00" * 8 + b"\x00\x00\x20\x01" + b"\x00\x00\x25\x01",  # sig=0 valid TD ptr
        0x01200008: b"FAKE_NOT_RTTI\x00",
        0x01100080: b"\x00\x00\x00\x00" + b"\x00" * 8 + b"\x00\x10\x20\x01" + b"\x00\x00\x25\x01",
        0x01201008: b".?AVTESObjectREFR@@\x00",
    }
    def reader(va: int, sz: int) -> bytes:
        return mem_fake.get(va, b"")[:sz]

    ok5_bad_sig, _ = agc.validate_rtti_col_and_vtable(reader, 0x01100000, 0x00400000, text_va, text_end, [0x00401000])
    ok5_bad_name, _ = agc.validate_rtti_col_and_vtable(reader, 0x01100040, 0x00400000, text_va, text_end, [0x00401000])
    ok5_bad_slot, _ = agc.validate_rtti_col_and_vtable(reader, 0x01100080, 0x00400000, text_va, text_end, [0x0106B000])
    ok5_good, _ = agc.validate_rtti_col_and_vtable(reader, 0x01100080, 0x00400000, text_va, text_end, [0x00401000, 0x00401010])
    check("NEG-5 Fake vtables rejected & valid RTTI accepted", (not ok5_bad_sig) and (not ok5_bad_name) and (not ok5_bad_slot) and ok5_good)

    # 6. Duplicate candidate & quarantined overlap caught by Guardian
    with tempfile.TemporaryDirectory() as td:
        _make_m07_fixture_root(td)
        man_p = os.path.join(td, "project/audit/are/m07_discovery_manifest.json")
        m = json.loads(open(man_p).read())
        m["recovered_functions"].append(dict(m["recovered_functions"][0]))
        open(man_p, "w").write(json.dumps(m))
        aud = Guardian(td)
        ok6 = agc.check_m07_are_integrity(aud)
        check("NEG-6 Duplicate candidate rejected by Guardian", ok6 is False, aud.checks[-1]["detail"])

    # 7. Coverage inflated / inconsistent / stale SHA caught by Guardian
    with tempfile.TemporaryDirectory() as td:
        _make_m07_fixture_root(td)
        cov_p = os.path.join(td, "project/audit/are/m07_coverage_final.json")
        c = json.loads(open(cov_p).read())
        c["percentages"]["aot_of_effective_code_pct"] = 99.99  # Inflated!
        open(cov_p, "w").write(json.dumps(c))
        aud = Guardian(td)
        ok7a = agc.check_m07_are_integrity(aud)

        c["percentages"]["aot_of_effective_code_pct"] = 96.7742
        c["text_partition_bytes"]["aot_covered_code_bytes"] = 950  # Partition > total!
        open(cov_p, "w").write(json.dumps(c))
        aud2 = Guardian(td)
        ok7b = agc.check_m07_are_integrity(aud2)
        check("NEG-7 Inflated/inconsistent coverage rejected by Guardian", (ok7a is False) and (ok7b is False))

    # 8. Uncompiled / unintegrated promotion caught by Guardian
    with tempfile.TemporaryDirectory() as td:
        _make_m07_fixture_root(td)
        man_p = os.path.join(td, "project/audit/are/m07_discovery_manifest.json")
        m = json.loads(open(man_p).read())
        m["recovered_functions"][0]["aot_compiled"] = False
        m["recovered_functions"][0]["state"] = "STRUCTURALLY_VALIDATED"
        open(man_p, "w").write(json.dumps(m))
        aud = Guardian(td)
        ok8a = agc.check_m07_are_integrity(aud)

        m["recovered_functions"][0]["aot_compiled"] = True
        m["recovered_functions"][0]["state"] = "AOT_COMPILED"
        m["recovered_functions"][0]["name"] = "sub_00DEAD00"  # Not in dispatch!
        m["recovered_functions"][0]["va"] = "0x00DEAD00"
        open(man_p, "w").write(json.dumps(m))
        aud2 = Guardian(td)
        ok8b = agc.check_m07_are_integrity(aud2)
        check("NEG-8 Uncompiled & undispatched promotions rejected", (ok8a is False) and (ok8b is False))

    # 9. Positive control: valid synthetic promotion + live workspace M07 integrity check
    ok_pos_unit, msg_pos_unit = agc.validate_candidate_promotion(
        {
            "va": "0x0040A490",
            "category": "CALLBACK",
            "channels": ["reloc_pointer", "gap_interval_start"],
            "preceded_by_boundary": True,
            "state": "AOT_COMPILED",
            "aot_compiled": True,
        },
        text_va, text_end, reloc_slots, aot_insn_bytes, embedded_data,
    )
    live_aud = Guardian(PROJECT_ROOT)
    ok_pos_live = agc.check_m07_are_integrity(live_aud)
    live_msg = live_aud.checks[-1]["detail"] if live_aud.checks else ""
    check("POS-9 Valid promotion & live M07 workspace verified", ok_pos_unit and (ok_pos_live is not False), f"{msg_pos_unit} | {live_msg}")

    print("=" * 78)
    print(f"  SUMMARY: {PASSED} PASS, {FAILED} FAIL (Total {PASSED + FAILED})")
    print("=" * 78)
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    raise SystemExit(run_all_tests())
