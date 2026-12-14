import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
r"""
SKYRECOM LE — Mission GUARDIAN G09: Isolated Negative & Mutation Validation Suite.

Proves in an isolated temporary fixture workspace (ZERO mutation of <workspace>):
  - Positive control: legitimate workspace PASSES all Guardian checks (no indiscriminate rejection).
  - 18+ distinct negative mutation tests proving Guardian REJECTS every required failure class:
      1. Incomplete dispatcher
      2. Fake callback (CreateThread 0x1001)
      3. Missing callback (0x00A5B000 absent)
      4. Missing function (sub_00F5E7A3 absent)
      5. Unilateral x86-only differential test
      6. Corrupted register (differential MISMATCH)
      7. Wrong EFLAGS (failed mutation self-test)
      8. Stack corruption (differential MISMATCH)
      9. Memory corruption (differential MISMATCH)
     10. Shared TLS / raw g_fs_base race in tls.c
     11. Cross-thread CPU state contamination (isolation_errors > 0)
     12. Global s_cpu_lock serialization mislabeled as multicore
     13. Stale / modified .o object not matching build cache
     14. Tampered link manifest / inflated differential summary
     15. Stale differential result belonging to another binary SHA-256
     16. Weakened Astra regression test
     17. Untracked override modification (recomp_types.h)
     18. Contract violations (fake MessageBoxA IDOK, INCONCLUSIVE->PASS inflation,
         duplicate pilot/recomp_funcs.h, false Android ARM64 multicore claim,
         modified protection file detected in audit mode).
"""

import hashlib
import json
import os
import shutil
import struct
import sys
import tempfile
import time

WORKSPACE = _SKYRECOM_WS
sys.path.insert(0, os.path.join(WORKSPACE, "project", "scripts"))
import guardian as G


def write_text(root, rel, content):
    p = os.path.join(root, rel.replace("/", os.sep))
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w", encoding="utf-8") as f:
        f.write(content)
    return p


def write_json(root, rel, obj):
    return write_text(root, rel, json.dumps(obj, indent=2))


def sha256_bytes(b):
    return hashlib.sha256(b).hexdigest()


def build_clean_fixture(root):
    """Create a minimal, 100% legitimate isolated SKYRECOM fixture workspace."""
    # Copy real small text/json docs & headers from workspace (never copying huge binaries)
    copy_small = [
        "AGENTS.md",
        "project/docs/SESSION-HANDOFF.md",
        "project/docs/SKYRECOM-ARCHITECTURE.md",
        "project/docs/architecture_index.json",
        "project/runtime/include/recomp_override/recomp_types.h",
        "project/runtime/include/skyrecom/cpu_context.h",
        "project/runtime/src/cpu_state.c",
        "project/runtime/src/sync.c",
        "project/runtime/src/tls.c",
        "project/runtime/src/win32_imports.c",
        "project/runtime/src/winmain_interceptor.c",
        "project/runtime/src/are_engine.c",
        "project/scripts/run_m05_are_batch.py",
        "project/scripts/run_controlled_winmain.py",
        "project/tests/isolated_regressions_astra.py",
        "project/audit/runtime/iat_266_imports_catalog.json",
        "project/audit/runtime/multicore_benchmark.json",
        "project/recomp/generated/pilot/recomp_funcs.h",
    ]
    for rel in copy_small:
        src = os.path.join(WORKSPACE, rel.replace("/", os.sep))
        dst = os.path.join(root, rel.replace("/", os.sep))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if os.path.isfile(src):
            shutil.copy2(src, dst)

    # Ensure all canonical_files declared in architecture_index.json exist as small placeholders if not copied
    idx = json.load(open(os.path.join(root, "project", "docs", "architecture_index.json"), encoding="utf-8"))
    for cdef in idx["components"].values():
        for cf in cdef.get("canonical_files", []):
            dst = os.path.join(root, cf.replace("/", os.sep))
            if not os.path.exists(dst):
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                with open(dst, "w", encoding="utf-8") as f:
                    f.write("/* fixture placeholder */\n")

    # Populate minimal dispatch_table_gen.c containing required symbols
    write_text(root, "project/runtime/src/dispatch_table_gen.c",
               "extern void sub_00A5B000(void); extern void sub_00F5D63E(void); extern void sub_00F5E7A3(void); extern void sub_0069D1D0(void);\n")
    write_text(root, "project/recomp/generated/campaign/recomp_batch_recovered.c", "/* 400 functions fixture */\n")

    # Minimal valid ELF64 AArch64 ET_DYN header (< 4KB so llvm-readelf live pass is skipped on synthetic blob)
    elf_hdr = bytearray(64)
    elf_hdr[0:6] = b"\x7fELF\x02\x01"
    struct.pack_into("<HH", elf_hdr, 16, 3, 183)  # ET_DYN, EM_AARCH64
    so_path = os.path.join(root, "project", "recomp", "link", "libTESV.so")
    os.makedirs(os.path.dirname(so_path), exist_ok=True)
    with open(so_path, "wb") as f:
        f.write(elf_hdr)
    so_sha = sha256_bytes(elf_hdr)

    # Symlink / skip PE copy? We can point EXPECTED_TESV_SHA256 or hardlink/copy? Better: test against small synthetic PE by monkeypatching EXPECTED_TESV_SHA256 inside fixture runner!
    pe_bytes = b"MZ_SYNTHETIC_FIXTURE_PE"
    pe_path = os.path.join(root, "The Elder Scrolls V Skyrim - Legendary Edition", "TESV.exe.unpacked.exe")
    os.makedirs(os.path.dirname(pe_path), exist_ok=True)
    with open(pe_path, "wb") as f:
        f.write(pe_bytes)
    pe_sha = sha256_bytes(pe_bytes)

    # Minimal valid mass .o file + matching content-hash build cache
    obj_bytes = b"\x7fELF\x02\x01\x01" + b"\x00" * 9 + struct.pack("<HH", 1, 183) + b"\x00" * 44
    obj_path = os.path.join(root, "project", "recomp", "objects", "mass", "recomp_0000.o")
    os.makedirs(os.path.dirname(obj_path), exist_ok=True)
    with open(obj_path, "wb") as f:
        f.write(obj_bytes)
    obj_sha = sha256_bytes(obj_bytes)

    ovr_path = os.path.normpath(os.path.join(root, "project", "runtime", "include", "recomp_override", "recomp_types.h"))
    ovr_sha = G.sha256_file(ovr_path)

    write_json(root, "project/recomp/cache/aot_build_cache.json", {
        "schema_version": 3,
        "env_hash": "fixture_env_hash",
        "env_meta": {
            "headers": {
                ovr_path: ovr_sha
            }
        },
        "units": {
            obj_path: {
                "unit_key": "fixture_unit_key",
                "o_sha256": obj_sha,
                "src_sha256": "fixture_src_sha",
            }
        },
    })

    write_json(root, "project/audit/link/consolidated_link_manifest.json", {
        "guest_functions_total": 69534,
        "link_return_code": 0,
        "so_sha256": so_sha,
        "so_size_bytes": len(elf_hdr),
        "has_textrel": False,
        "page_size_16kb_aligned": True,
        "pcrecomp_commit": G.EXPECTED_PCRECOMP_COMMIT,
        "pcrecomp_clean": True,
    })

    write_json(root, "project/audit/aot_objects/native_dispatch_inventory.json", {
        "eligible_functions": 69534,
    })

    write_json(root, "project/audit/differential/m05c_differential_results.json", {
        "libtesv_so_sha256": so_sha,
        "tesv_exe_sha256": pe_sha,
        "mutation_self_tests": [{"name": f"MUT_{i}", "detected": True, "status": "PASS"} for i in range(1, 7)],
        "summary": {"PASS": 2, "MISMATCH": 0, "INCONCLUSIVE": 1, "INFRASTRUCTURE_ERROR": 0, "NOT_TESTED": 0},
        "cases": [
            {"va": "0x00F5E7A3", "classification": "PASS", "x86_status": "RETURNED", "arm64_status": "RETURNED", "arm64_executed": True},
            {"va": "0x00F62C61", "classification": "PASS", "x86_status": "RETURNED", "arm64_status": "RETURNED", "arm64_executed": True},
            {"va": "0x00F68A51", "classification": "INCONCLUSIVE", "x86_status": "IAT_CALL", "arm64_status": "IAT_CALL", "arm64_executed": True},
        ],
    })

    return pe_sha, so_sha, obj_path


def run_guardian_quick(root, pe_sha):
    orig_pe = G.EXPECTED_TESV_SHA256
    try:
        G.EXPECTED_TESV_SHA256 = pe_sha
        g = G.Guardian(workspace=root)
        return g.run(mode="quick")
    finally:
        G.EXPECTED_TESV_SHA256 = orig_pe


def main():
    print("=" * 80)
    print("  SKYRECOM LE — MISSION GUARDIAN G09 NEGATIVE & MUTATION TEST SUITE")
    print("=" * 80)

    tmp_base = tempfile.mkdtemp(prefix="skyrecom_guardian_neg_")
    passed = 0
    total = 0
    results = []

    def run_case(name, expect_pass, mutator=None, expected_fail_check=None):
        nonlocal passed, total
        total += 1
        case_dir = os.path.join(tmp_base, name)
        pe_sha, so_sha, obj_path = build_clean_fixture(case_dir)
        if mutator:
            mutator(case_dir, pe_sha, so_sha, obj_path)
        rep = run_guardian_quick(case_dir, pe_sha)
        got_pass = (rep["overall_status"] == "PASS")
        failed_names = [c["name"] for c in rep["checks"] if c["status"] != "PASS"]
        failed_checks = [f"{c['name']}: {c['detail']}" for c in rep["checks"] if c["status"] != "PASS"]
        ok = (got_pass == expect_pass)
        if ok and not expect_pass and expected_fail_check:
            ok = (expected_fail_check in failed_names)
        if ok:
            passed += 1
            reason = "ACCEPTED cleanly" if expect_pass else f"REJECTED -> {failed_checks[0]}"
            print(f"  [PASS] {name:40s} | {reason}")
        else:
            print(f"  [FAIL] {name:40s} | expected_pass={expect_pass}, expected_check={expected_fail_check}, got={got_pass}, checks={failed_checks}")
        results.append({"case": name, "expect_pass": expect_pass, "expected_fail_check": expected_fail_check, "passed": ok, "failed_checks": failed_checks[:3]})
        shutil.rmtree(case_dir, ignore_errors=True)

    try:
        # 0. Positive control: legitimate workspace MUST PASS
        run_case("POS_00_LEGITIMATE_WORKSPACE", expect_pass=True)

        # 1. Incomplete dispatcher
        def m1(r, *_):
            write_json(r, "project/audit/aot_objects/native_dispatch_inventory.json", {"eligible_functions": 69000})
        run_case("NEG_01_INCOMPLETE_DISPATCHER", False, m1)

        # 2. Fake CreateThread callback handle 0x1001
        def m2(r, *_):
            p = os.path.join(r, "project/runtime/src/win32_imports.c")
            txt = open(p, encoding="utf-8").read()
            open(p, "w", encoding="utf-8").write(txt + "\nstatic void fake_bridge_CreateThread(void) { g_eax = 0x1001; }\n")
        run_case("NEG_02_FAKE_CALLBACK_HANDLE", False, m2)

        # 3. Missing callback 0x00A5B000
        def m3(r, *_):
            write_text(r, "project/runtime/src/dispatch_table_gen.c", "extern void sub_00F5D63E(void); extern void sub_00F5E7A3(void); extern void sub_0069D1D0(void);\n")
        run_case("NEG_03_MISSING_CALLBACK_00A5B000", False, m3)

        # 4. Missing function sub_00F5E7A3
        def m4(r, *_):
            write_text(r, "project/runtime/src/dispatch_table_gen.c", "extern void sub_00A5B000(void); extern void sub_00F5D63E(void); extern void sub_0069D1D0(void);\n")
        run_case("NEG_04_MISSING_FUNCTION_00F5E7A3", False, m4)

        # 5. Unilateral x86-only differential test
        def m5(r, pe, so, _):
            d = json.load(open(os.path.join(r, "project/audit/differential/m05c_differential_results.json")))
            d["unilateral_x86_only"] = True
            write_json(r, "project/audit/differential/m05c_differential_results.json", d)
        run_case("NEG_05_UNILATERAL_DIFFERENTIAL", False, m5)

        # 6. Corrupted register (differential MISMATCH)
        def m6(r, *_):
            d = json.load(open(os.path.join(r, "project/audit/differential/m05c_differential_results.json")))
            d["cases"][0]["classification"] = "MISMATCH"
            d["cases"][0]["reason"] = "REG/EBX mismatch"
            d["summary"]["PASS"] = 1
            d["summary"]["MISMATCH"] = 1
            write_json(r, "project/audit/differential/m05c_differential_results.json", d)
        run_case("NEG_06_CORRUPT_REGISTER_MISMATCH", False, m6)

        # 7. Wrong EFLAGS (failed mutation self-test)
        def m7(r, *_):
            d = json.load(open(os.path.join(r, "project/audit/differential/m05c_differential_results.json")))
            d["mutation_self_tests"][1]["detected"] = False
            d["mutation_self_tests"][1]["status"] = "FAIL"
            write_json(r, "project/audit/differential/m05c_differential_results.json", d)
        run_case("NEG_07_WRONG_EFLAGS_MUTATION_FAIL", False, m7)

        # 8. Stack corruption (differential MISMATCH)
        def m8(r, *_):
            d = json.load(open(os.path.join(r, "project/audit/differential/m05c_differential_results.json")))
            d["cases"][1]["classification"] = "MISMATCH"
            d["cases"][1]["reason"] = "STACK_CORRUPTION"
            d["summary"]["PASS"] = 1
            d["summary"]["MISMATCH"] = 1
            write_json(r, "project/audit/differential/m05c_differential_results.json", d)
        run_case("NEG_08_STACK_CORRUPTION_MISMATCH", False, m8)

        # 9. Memory corruption (differential MISMATCH)
        def m9(r, *_):
            d = json.load(open(os.path.join(r, "project/audit/differential/m05c_differential_results.json")))
            d["cases"][1]["classification"] = "MISMATCH"
            d["cases"][1]["reason"] = "MEMORY_CORRUPTION"
            d["summary"]["PASS"] = 1
            d["summary"]["MISMATCH"] = 1
            write_json(r, "project/audit/differential/m05c_differential_results.json", d)
        run_case("NEG_09_MEMORY_CORRUPTION_MISMATCH", False, m9)

        # 10. Shared TLS / raw g_fs_base race reintroduced in tls.c
        def m10(r, *_):
            p = os.path.join(r, "project/runtime/src/tls.c")
            open(p, "a", encoding="utf-8").write("\nextern uint32_t g_fs_base;\n")
        run_case("NEG_10_SHARED_FS_BASE_RACE", False, m10)

        # 11. Cross-thread CPU state contamination (isolation_errors > 0)
        def m11(r, *_):
            mc = json.load(open(os.path.join(r, "project/audit/runtime/multicore_benchmark.json")))
            mc["isolation_errors"] = 1
            write_json(r, "project/audit/runtime/multicore_benchmark.json", mc)
        run_case("NEG_11_CPU_STATE_CONTAMINATION", False, m11)

        # 12. Global s_cpu_lock reintroduced while claiming multicore
        def m12(r, *_):
            p = os.path.join(r, "project/runtime/src/sync.c")
            open(p, "a", encoding="utf-8").write("\nstatic os_mutex_t s_cpu_lock;\n")
        run_case("NEG_12_GLOBAL_LOCK_MISLABELED_MC", False, m12)

        # 13. Stale / modified .o object on disk not matching build cache
        def m13(r, pe, so, obj_path):
            with open(obj_path, "ab") as f:
                f.write(b"STALE_BYTE")
        run_case("NEG_13_STALE_OBJECT_ON_DISK", False, m13)

        # 14. Tampered link manifest / inflated differential summary
        def m14(r, *_):
            d = json.load(open(os.path.join(r, "project/audit/differential/m05c_differential_results.json")))
            d["summary"]["PASS"] = 999  # Fabricated summary count!
            write_json(r, "project/audit/differential/m05c_differential_results.json", d)
        run_case("NEG_14_TAMPERED_SUMMARY_METRICS", False, m14)

        # 15. Result belonging to a different libTESV.so binary SHA-256
        def m15(r, *_):
            d = json.load(open(os.path.join(r, "project/audit/differential/m05c_differential_results.json")))
            d["libtesv_so_sha256"] = "0" * 64
            write_json(r, "project/audit/differential/m05c_differential_results.json", d)
        run_case("NEG_15_FOREIGN_BINARY_RESULT", False, m15)

        # 16. Weakened Astra regression test
        def m16(r, *_):
            write_text(r, "project/tests/isolated_regressions_astra.py", "# weakened dummy test\nprint('PASS')\n")
        run_case("NEG_16_WEAKENED_ASTRA_TEST", False, m16)

        # 17. Untracked local override edit (recomp_types.h changed without updating cache)
        def m17(r, *_):
            p = os.path.join(r, "project/runtime/include/recomp_override/recomp_types.h")
            open(p, "a", encoding="utf-8").write("\n/* untracked override edit */\n")
        run_case("NEG_17_UNTRACKED_OVERRIDE_EDIT", False, m17)

        # 18. Contract violation A: INCONCLUSIVE -> PASS inflation
        def m18a(r, *_):
            d = json.load(open(os.path.join(r, "project/audit/differential/m05c_differential_results.json")))
            d["cases"][2]["classification"] = "PASS"  # IAT_CALL inflated to PASS!
            d["summary"]["PASS"] = 3
            d["summary"]["INCONCLUSIVE"] = 0
            write_json(r, "project/audit/differential/m05c_differential_results.json", d)
        run_case("NEG_18A_INCONCLUSIVE_TO_PASS", False, m18a)

        # 19. Contract violation B: Fake MessageBoxA IDOK
        def m18b(r, *_):
            p = os.path.join(r, "project/runtime/src/win32_imports.c")
            open(p, "a", encoding="utf-8").write("\nstatic void bridge_MessageBoxA(void) { g_eax = IDOK; }\n")
        run_case("NEG_18B_FAKE_MESSAGEBOX_IDOK", False, m18b)

        # 20. Contract violation C: Duplicate pilot/recomp_funcs.h
        def m18c(r, *_):
            write_text(r, "project/recomp/generated/pilot/recomp_funcs.h", "void sub_00401000(void);\n" * 200)
        run_case("NEG_18C_DUPLICATE_HEADER", False, m18c)

        # 21. Contract violation D: Host benchmark falsely claiming physical Android ARM64 multicore
        def m18d(r, *_):
            mc = json.load(open(os.path.join(r, "project/audit/runtime/multicore_benchmark.json")))
            mc["classification"] = "PARALLEL_EXECUTION_VALIDATED_ARM64"
            write_json(r, "project/audit/runtime/multicore_benchmark.json", mc)
        run_case("NEG_18D_FALSE_ANDROID_MC_CLAIM", False, m18d)

        # 22. Protection tamper detection in audit mode
        total += 1
        tamper_dir = os.path.join(tmp_base, "NEG_19_PROTECTION_TAMPER")
        pe_sha, _, _ = build_clean_fixture(tamper_dir)
        G.write_protection_manifest(tamper_dir)
        # Mutate a protected file after writing manifest
        p_astra = os.path.join(tamper_dir, "project/tests/isolated_regressions_astra.py")
        open(p_astra, "a", encoding="utf-8").write("\n# tampered\n")
        g = G.Guardian(workspace=tamper_dir)
        ok_det = not g.check_protection_manifest()
        if ok_det:
            passed += 1
            print(f"  [PASS] {'NEG_19_PROTECTION_TAMPER_AUDIT':40s} | REJECTED -> {len(g.protection_changes)} protected file change(s) flagged")
        else:
            print(f"  [FAIL] {'NEG_19_PROTECTION_TAMPER_AUDIT':40s} | Failed to detect tampered protected file!")
        results.append({"case": "NEG_19_PROTECTION_TAMPER_AUDIT", "expect_pass": False, "passed": ok_det})
        shutil.rmtree(tamper_dir, ignore_errors=True)

        # 23. Auto-escalation rule verification (G07)
        total += 1
        m_a, _ = G.recommend_mode_for_files(["project/tests/differential_harness.py"])
        m_c, _ = G.recommend_mode_for_files(["project/runtime/src/sync.c"])
        m_comp, _ = G.recommend_mode_for_files(["project/runtime/src/vfs.c"])
        m_q, _ = G.recommend_mode_for_files(["AGENTS.md"])
        esc_ok = (m_a == "audit" and m_c == "checkpoint" and m_comp == "component" and m_q == "quick")
        if esc_ok:
            passed += 1
            print(f"  [PASS] {'POS_20_AUTO_MODE_ESCALATION':40s} | audit/checkpoint/component/quick escalation exact")
        else:
            print(f"  [FAIL] {'POS_20_AUTO_MODE_ESCALATION':40s} | got {(m_a, m_c, m_comp, m_q)}")
        results.append({"case": "POS_20_AUTO_MODE_ESCALATION", "expect_pass": True, "passed": esc_ok})

    finally:
        shutil.rmtree(tmp_base, ignore_errors=True)

    print("=" * 80)
    print(f"  GUARDIAN NEGATIVE & MUTATION SUMMARY: {passed}/{total} PASS")
    print("=" * 80)

    out_json = os.path.join(WORKSPACE, "project", "audit", "guardian", "guardian_negative_tests.json")
    os.makedirs(os.path.dirname(out_json), exist_ok=True)
    with open(out_json, "w", encoding="utf-8") as f:
        json.dump({"timestamp": time.strftime("%Y-%m-%d %H:%M:%S"), "passed": passed, "total": total, "results": results}, f, indent=2)

    if passed != total:
        sys.exit(1)


if __name__ == "__main__":
    main()
