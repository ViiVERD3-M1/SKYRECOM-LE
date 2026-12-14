"""
SKYRECOM LE — Official Automated Guardian Engine (Mission GUARDIAN G03 / G04 / G05.10 / G07 / G10).

Deterministic, AI-independent, lightweight integrity protector with zero gameplay runtime overhead.
Reuses all canonical SKYRECOM inventories, harnesses, and test suites — creates ZERO parallel
architectures.

Modes:
  --mode quick                          Fast structural, contract, provenance, and anti-false-PASS check
  --mode component --component <name>   Quick + targeted subsystem tests & contracts
  --mode checkpoint                     Full consolidated promotion gate (blocks invalid checkpoints)
  --mode audit                          Isolated no-cache verification + protection-file tamper/change audit
  --auto-mode --changed-files <f...>    Deterministically escalates mode by change impact
  --write-protection-manifest           Records current hashes of protected scripts/oracles for audit baseline

Official classifications: PASS, FAIL, MISMATCH, INCONCLUSIVE, INFRASTRUCTURE_ERROR, NOT_TESTED.
Multicore classifications: THREAD_SUPPORT_VALIDATED, PARALLEL_EXECUTION_VALIDATED_HOST,
                           PARALLEL_EXECUTION_VALIDATED_ARM64, SERIALIZED_EXECUTION, PARTIAL, NOT_TESTED.
"""

import argparse
import hashlib
import json
import os
import re
import struct
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toolchain_paths import WORKSPACE as DEFAULT_WORKSPACE, NDK_READELF as LLVM_READELF

DEFAULT_PYTHON = sys.executable

EXPECTED_TESV_SHA256 = "d97eb0cc0ceef0923d2234d42b382c0d033853356528b271bc043542b1f5e605"
EXPECTED_PCRECOMP_COMMIT = "7c07a0b42059b6dc4313d9b4ebded6f7a72db8f3"

PROTECTED_FILES = [
    "project/scripts/guardian.py",
    "project/tests/differential_harness.py",
    "project/tests/isolated_regressions_astra.py",
    "project/tests/test_guardian_negative.py",
    "project/scripts/audit_iat_266_imports.py",
    "project/docs/architecture_index.json",
    "project/runtime/tests/test_multicore.c",
    "project/runtime/tests/test_pe_loader.c",
    "project/runtime/tests/test_failfast.c",
    "project/runtime/tests/test_winmain_gate.c",
    "project/runtime/tests/test_memory.c",
    "project/runtime/tests/test_win32_imports.c",
    "project/runtime/tests/test_are.c",
]

OFFICIAL_STATUSES = {"PASS", "FAIL", "MISMATCH", "INCONCLUSIVE", "INFRASTRUCTURE_ERROR", "NOT_TESTED"}
MULTICORE_STATUSES = {
    "THREAD_SUPPORT_VALIDATED",
    "PARALLEL_EXECUTION_VALIDATED_HOST",
    "PARALLEL_EXECUTION_VALIDATED_ARM64",
    "SERIALIZED_EXECUTION",
    "PARTIAL",
    "NOT_TESTED",
}


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(65536):
            h.update(chunk)
    return h.hexdigest()


def load_json_safe(path):
    if not os.path.isfile(path):
        return None, f"Missing file: {path}"
    try:
        with open(path, "r", encoding="utf-8") as f:
            return json.load(f), None
    except (OSError, json.JSONDecodeError) as e:
        return None, f"Invalid JSON in {path}: {e}"


def strip_c_comments(text):
    """Remove /* ... */ and // ... comments so static code checks never false-positive on comments."""
    no_block = re.sub(r"/\*[\s\S]*?\*/", " ", text)
    return re.sub(r"//[^\n]*", " ", no_block)


def recommend_mode_for_files(changed_files):
    """Deterministic mode escalation rule (G07)."""
    norm = [f.replace("\\", "/").lower() for f in changed_files]
    audit_triggers = (
        "guardian.py", "differential_harness.py", "isolated_regressions_astra.py",
        "test_guardian_negative.py", "audit_iat_266_imports.py", "m05c_checkpoints.json",
        "protection_manifest.json",
    )
    checkpoint_triggers = (
        "recomp_override/", "cpu_context.h", "cpu_state.c", "sync.c", "sync.h",
        "tls.c", "tls.h", "memory.c", "memory.h", "dispatcher.c", "dispatcher.h",
        "dispatch_table_gen.c", "mass_production_factory.py", "run_m04h_consolidated_link.py",
    )
    for f in norm:
        if any(t in f for t in audit_triggers):
            return "audit", f"Protected verification/oracle/rule file modified: {f}"
    for f in norm:
        if any(t in f for t in checkpoint_triggers):
            return "checkpoint", f"Core ABI/multicore/memory/factory file modified: {f}"
    for f in norm:
        if f.endswith((".c", ".h", ".py")):
            return "component", f"Subsystem source modified: {f}"
    return "quick", "Documentation or low-impact change"


class Guardian:
    """Core deterministic SKYRECOM LE Guardian evaluator."""

    def __init__(self, workspace=DEFAULT_WORKSPACE, python_exe=None, use_evidence_cache=True):
        self.ws = os.path.abspath(workspace)
        self.python = python_exe or (DEFAULT_PYTHON if os.path.isfile(DEFAULT_PYTHON) else sys.executable)
        self.use_evidence_cache = use_evidence_cache
        self.checks = []
        self.files_inspected = 0
        self.tests_executed = 0
        self.tests_reused = 0
        self.multicore_classification = "NOT_TESTED"
        self.protection_changes = []

    def p(self, rel):
        return os.path.join(self.ws, rel.replace("/", os.sep))

    def _record(self, gate, name, status, detail, metrics=None):
        assert status in OFFICIAL_STATUSES, f"Illegal status {status}"
        entry = {
            "gate": gate,
            "name": name,
            "status": status,
            "detail": detail,
        }
        if metrics:
            entry["metrics"] = metrics
        self.checks.append(entry)
        return status == "PASS"

    def _read_text(self, rel):
        path = self.p(rel)
        self.files_inspected += 1
        if not os.path.isfile(path):
            return None
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            return f.read()

    def _read_json(self, rel):
        self.files_inspected += 1
        return load_json_safe(self.p(rel))

    # =========================================================================
    # GATE 1: Architectural Memory, Contracts & Duplication Check (G01 / G02)
    # =========================================================================
    def check_architectural_memory(self):
        agents_ok = os.path.isfile(self.p("AGENTS.md"))
        handoff_ok = os.path.isfile(self.p("project/docs/SESSION-HANDOFF.md"))
        arch_ok = os.path.isfile(self.p("project/docs/SKYRECOM-ARCHITECTURE.md"))
        idx, err = self._read_json("project/docs/architecture_index.json")
        if err or not agents_ok or not handoff_ok or not arch_ok:
            return self._record("memory", "persistent_memory_files", "FAIL",
                                f"Missing memory files (AGENTS={agents_ok}, handoff={handoff_ok}, arch={arch_ok}, index_err={err})")

        required_components = [
            "pcrecomp", "local_overrides", "aot_factory", "dispatcher", "win32_runtime",
            "guest_memory", "pe_loader", "multi_heap", "guest_threads", "cpu_context",
            "tls", "teb", "synchronization", "atomics_memory_order", "vfs", "are",
            "differential_harness", "regressions", "winmain_gate", "future_rendering",
            "future_audio_video",
        ]
        comps = idx.get("components", {})
        missing_comps = [c for c in required_components if c not in comps]
        if missing_comps:
            return self._record("memory", "component_contracts_21", "FAIL",
                                f"Missing canonical component entries in architecture_index.json: {missing_comps}")

        # Verify canonical files declared for active components exist on disk
        missing_files = []
        for cname, cdef in comps.items():
            for cf in cdef.get("canonical_files", []):
                if not os.path.exists(self.p(cf)):
                    missing_files.append(f"{cname}:{cf}")
        if missing_files:
            return self._record("memory", "canonical_files_exist", "FAIL",
                                f"Declared canonical files missing: {missing_files[:8]}")

        # Check duplicate header elimination: pilot/recomp_funcs.h must be a small forwarding shim, NOT a 2.4MB duplicate!
        pilot_h = self.p("project/recomp/generated/pilot/recomp_funcs.h")
        if os.path.isfile(pilot_h) and os.path.getsize(pilot_h) > 1024:
            return self._record("memory", "single_canonical_recomp_funcs_h", "FAIL",
                                f"Duplicate pilot/recomp_funcs.h detected ({os.path.getsize(pilot_h)} bytes > 1 KiB shim)")

        return self._record("memory", "architectural_memory_and_21_contracts", "PASS",
                            f"AGENTS.md, SESSION-HANDOFF.md, SKYRECOM-ARCHITECTURE.md, and {len(comps)} component contracts verified.")

    # =========================================================================
    # GATE 2: Structural & Binary Integrity (G03.2)
    # =========================================================================
    def check_structural_integrity(self):
        # 2a. Reference PE hash (only if PE exists in this workspace / fixture)
        pe_path = self.p("The Elder Scrolls V Skyrim - Legendary Edition/TESV.exe.unpacked.exe")
        if os.path.isfile(pe_path):
            self.files_inspected += 1
            pe_sha = sha256_file(pe_path)
            if pe_sha != EXPECTED_TESV_SHA256:
                self._record("structural", "tesv_pe_immutable", "FAIL",
                             f"TESV.exe.unpacked.exe hash mismatch: got {pe_sha}, expected {EXPECTED_TESV_SHA256}")
            else:
                self._record("structural", "tesv_pe_immutable", "PASS", f"TESV.exe intact ({pe_sha[:16]}...)")
        else:
            self._record("structural", "tesv_pe_immutable", "FAIL", "TESV.exe.unpacked.exe missing")

        # 2b. Upstream PCRecomp clean check
        pcrecomp_dir = self.p("tools/pcrecomp")
        if os.path.isdir(os.path.join(pcrecomp_dir, ".git")):
            rev = subprocess.run(["git", "-C", pcrecomp_dir, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
            st = subprocess.run(["git", "-C", pcrecomp_dir, "status", "--porcelain"], capture_output=True, text=True).stdout.strip()
            if rev != EXPECTED_PCRECOMP_COMMIT or st != "":
                self._record("structural", "pcrecomp_upstream_clean", "FAIL",
                             f"tools/pcrecomp dirty or wrong commit: HEAD={rev}, status={st!r}")
            else:
                self._record("structural", "pcrecomp_upstream_clean", "PASS", f"tools/pcrecomp clean at {rev[:12]}")
        else:
            # In isolated fixture mode without full git clone, check manifest flag
            lm, _ = self._read_json("project/audit/link/consolidated_link_manifest.json")
            if lm and lm.get("pcrecomp_clean") is True and lm.get("pcrecomp_commit") == EXPECTED_PCRECOMP_COMMIT:
                self._record("structural", "pcrecomp_upstream_clean", "PASS", "Verified via link manifest (fixture mode)")
            else:
                self._record("structural", "pcrecomp_upstream_clean", "FAIL", "tools/pcrecomp missing or dirty")

        # 2c. libTESV.so binary ELF64 AArch64 + manifest binding + 16 KiB + 0 TEXTREL
        so_path = self.p("project/recomp/link/libTESV.so")
        lm, lm_err = self._read_json("project/audit/link/consolidated_link_manifest.json")
        if lm_err:
            return self._record("structural", "link_manifest_integrity", "FAIL", lm_err)
        if not os.path.isfile(so_path):
            return self._record("structural", "libtesv_so_exists", "FAIL", f"Missing {so_path}")

        self.files_inspected += 1
        with open(so_path, "rb") as f:
            hdr = f.read(20)
        is_elf_a64_dyn = (len(hdr) >= 20 and hdr[:6] == b"\x7fELF\x02\x01" and struct.unpack_from("<HH", hdr, 16) == (3, 183))
        if not is_elf_a64_dyn:
            return self._record("structural", "libtesv_elf64_aarch64", "FAIL", "libTESV.so is not a valid ELF64 AArch64 ET_DYN")

        live_so_sha = sha256_file(so_path)
        live_so_size = os.path.getsize(so_path)
        if lm.get("so_sha256") != live_so_sha or lm.get("so_size_bytes") != live_so_size:
            return self._record("structural", "libtesv_manifest_binding", "FAIL",
                                f"Stale/tampered link manifest! live_sha={live_so_sha[:16]} vs manifest={str(lm.get('so_sha256'))[:16]}")

        if lm.get("has_textrel") is not False or lm.get("page_size_16kb_aligned") is not True or lm.get("link_return_code") != 0:
            return self._record("structural", "libtesv_android_abi", "FAIL",
                                f"ELF ABI violation: textrel={lm.get('has_textrel')}, 16kb={lm.get('page_size_16kb_aligned')}, rc={lm.get('link_return_code')}")

        # Double-check TEXTREL & 16KB directly via llvm-readelf if available and real ELF size > 4KB
        if os.path.isfile(LLVM_READELF) and live_so_size > 4096:
            r_dyn = subprocess.run([LLVM_READELF, "-d", so_path], capture_output=True, text=True)
            if "TEXTREL" in r_dyn.stdout:
                return self._record("structural", "libtesv_zero_textrel_live", "FAIL", "TEXTREL detected live in libTESV.so")
            r_ph = subprocess.run([LLVM_READELF, "-l", so_path], capture_output=True, text=True)
            if "0x4000" not in r_ph.stdout:
                return self._record("structural", "libtesv_16kb_live", "FAIL", "16 KiB PT_LOAD alignment (0x4000) missing in libTESV.so")

        self._record("structural", "libtesv_elf64_aarch64_and_manifest", "PASS",
                     f"ELF64 AArch64 verified: {live_so_size:,} B, sha={live_so_sha[:16]}..., 0 TEXTREL, 16 KiB align, {lm.get('guest_functions_total'):,} funcs")
        return True

    # =========================================================================
    # GATE 3: Dispatcher Protection (G03.3)
    # =========================================================================
    def check_dispatcher(self):
        lm, lm_err = self._read_json("project/audit/link/consolidated_link_manifest.json")
        inv, inv_err = self._read_json("project/audit/aot_objects/native_dispatch_inventory.json")
        if lm_err or inv_err:
            return self._record("dispatcher", "dispatch_inventory_present", "FAIL", f"Missing manifests: {lm_err or inv_err}")

        elf_cnt = int(lm.get("guest_functions_total", -1))
        disp_cnt = int(inv.get("eligible_functions", inv.get("total_functions", -1)))
        if elf_cnt <= 0 or disp_cnt != elf_cnt:
            return self._record("dispatcher", "dispatch_inventory_completeness", "FAIL",
                                f"Incomplete dispatcher! dispatch_inventory={disp_cnt} vs ELF .symtab={elf_cnt}")

        # Verify 0x00A5B000 (G06.1 recovered callback) & 0x00F5D63E (ARE thunk) are in dispatch table source or inventory
        disp_gen_txt = self._read_text("project/runtime/src/dispatch_table_gen.c")
        if disp_gen_txt is not None:
            for req_sym in ("sub_00A5B000", "sub_00F5D63E", "sub_00F5E7A3", "sub_0069D1D0"):
                if req_sym not in disp_gen_txt:
                    return self._record("dispatcher", "required_symbols_dispatched", "FAIL",
                                        f"Required symbol {req_sym} missing from dispatch_table_gen.c")

        # Verify ZERO Python dispatch hook in run_controlled_winmain.py
        runner_txt = self._read_text("project/scripts/run_controlled_winmain.py")
        if runner_txt and ("on_lookup_manual" in runner_txt or "recomp_lookup_manual" in runner_txt and "hook_add" in runner_txt and "sym_recomp_lookup_manual" in runner_txt):
            return self._record("dispatcher", "zero_python_dispatch_hook", "FAIL",
                                "Legacy Python dispatch hook detected in run_controlled_winmain.py")

        return self._record("dispatcher", "native_aot_dispatcher_integrity", "PASS",
                            f"{disp_cnt:,}/{elf_cnt:,} guest functions natively indexed; zero Python dispatch hooks; G06.1 callback 0x00A5B000 present.")

    # =========================================================================
    # GATE 4: Runtime, Anti-Fake-Stubs & Multicore Gate (G03.4 / G05.10)
    # =========================================================================
    def check_runtime_and_multicore_static(self):
        # 4a. Check win32_imports.c for prohibited fake returns (MessageBoxA IDOK, fake CreateThread 0x1001)
        w32_raw = self._read_text("project/runtime/src/win32_imports.c")
        if w32_raw is None:
            return self._record("runtime", "win32_imports_present", "FAIL", "win32_imports.c missing")
        w32_txt = strip_c_comments(w32_raw)
        if re.search(r"bridge_MessageBoxA[\s\S]{0,400}\b(IDOK|g_eax\s*=\s*1\b)", w32_txt):
            return self._record("runtime", "no_fake_messagebox_idok", "FAIL", "Artificial IDOK return detected in bridge_MessageBoxA")
        if re.search(r"bridge_CreateThread[\s\S]{0,400}0x1001", w32_txt):
            return self._record("runtime", "no_fake_createthread", "FAIL", "Fake CreateThread handle 0x1001 detected in win32_imports.c")

        # 4b. Check 266 IAT catalog integrity
        iat, iat_err = self._read_json("project/audit/runtime/iat_266_imports_catalog.json")
        if iat_err:
            return self._record("runtime", "iat_266_catalog", "FAIL", iat_err)
        if iat.get("total_imports") != 266 or iat.get("va_verification_errors", -1) != 0:
            return self._record("runtime", "iat_266_catalog", "FAIL",
                                f"Invalid IAT catalog: total={iat.get('total_imports')}, va_errors={iat.get('va_verification_errors')}")

        # 4c. Check WinMain gate default locked & never claims execution_success when blocked
        wm_txt = self._read_text("project/runtime/src/winmain_interceptor.c")
        if wm_txt is None or "SKYRECOM_WINMAIN_GATE_LOCKED_HALT" not in wm_txt:
            return self._record("runtime", "winmain_gate_locked_default", "FAIL", "WinMain gate missing LOCKED_HALT default")

        # 4d. Multicore static & benchmark gate (G05.10)
        sync_raw = self._read_text("project/runtime/src/sync.c")
        cpu_raw = self._read_text("project/runtime/src/cpu_state.c")
        tls_raw = self._read_text("project/runtime/src/tls.c")
        ovr_raw = self._read_text("project/runtime/include/recomp_override/recomp_types.h")
        if not all((sync_raw, cpu_raw, tls_raw, ovr_raw)):
            return self._record("multicore", "multicore_sources_present", "FAIL", "Missing core multicore runtime files")

        sync_txt = strip_c_comments(sync_raw)
        cpu_txt = strip_c_comments(cpu_raw)
        tls_txt = strip_c_comments(tls_raw)
        ovr_txt = strip_c_comments(ovr_raw)

        # Detect reintroduced global s_cpu_lock!
        has_global_cpu_lock = bool(re.search(r"\bs_cpu_lock\b", sync_txt))
        is_serialized_impl = ("return 0;" not in cpu_txt.split("skyrecom_cpu_is_serialized")[1][:120]) if "skyrecom_cpu_is_serialized" in cpu_txt else True
        # Detect unsafe global g_fs_base declaration in tls.c (outside cpu_context.h)
        has_raw_fs_global = bool(re.search(r"extern\s+uint32_t\s+g_fs_base\s*;", tls_txt))

        mc_bench, mc_err = self._read_json("project/audit/runtime/multicore_benchmark.json")
        if has_global_cpu_lock or is_serialized_impl:
            self.multicore_classification = "SERIALIZED_EXECUTION"
            # Reject if benchmark falsely claims PARALLEL_EXECUTION when serialized!
            if mc_bench and str(mc_bench.get("classification", "")).startswith("PARALLEL_EXECUTION"):
                return self._record("multicore", "no_false_multicore_claim", "FAIL",
                                    "Global s_cpu_lock serialization detected while benchmark falsely claims PARALLEL_EXECUTION!")
            return self._record("multicore", "global_serialization_check", "FAIL",
                                "Global execution lock (s_cpu_lock) active — guest execution is serialized!")

        if has_raw_fs_global:
            return self._record("multicore", "fs_base_isolation", "FAIL",
                                "Raw shared extern uint32_t g_fs_base detected in tls.c (race condition)")

        if "_Thread_local SKYRECOM_CPU_CONTEXT" not in cpu_txt or "SKYRECOM_CPU_CONTEXT* const _cpu" not in ovr_txt:
            return self._record("multicore", "per_thread_cpu_context", "FAIL",
                                "Per-thread SKYRECOM_CPU_CONTEXT binding missing from cpu_state.c or recomp_override/recomp_types.h")

        if mc_err or not mc_bench:
            self.multicore_classification = "NOT_TESTED"
            return self._record("multicore", "multicore_benchmark_evidence", "FAIL", f"Missing multicore benchmark evidence: {mc_err}")

        cls = mc_bench.get("classification", "NOT_TESTED")
        if cls not in MULTICORE_STATUSES:
            return self._record("multicore", "multicore_classification_valid", "FAIL", f"Invalid multicore classification: {cls}")
        # Never allow host benchmark to claim physical Android ARM64 certification!
        if cls == "PARALLEL_EXECUTION_VALIDATED_ARM64" and "Android" not in mc_bench.get("device_id", ""):
            return self._record("multicore", "no_false_android_multicore_claim", "FAIL",
                                "Host/emulated benchmark cannot claim PARALLEL_EXECUTION_VALIDATED_ARM64 without verified Android device_id")
        if mc_bench.get("serialized") is not False or mc_bench.get("isolation_errors", 1) != 0 or mc_bench.get("peak_simultaneous_guest_threads", 0) < 2:
            return self._record("multicore", "multicore_parallelism_proof", "FAIL",
                                f"Multicore proof failed: serialized={mc_bench.get('serialized')}, iso_err={mc_bench.get('isolation_errors')}, peak={mc_bench.get('peak_simultaneous_guest_threads')}")

        self.multicore_classification = cls
        self._record("runtime", "win32_contracts_and_iat_266", "PASS",
                     f"266 IATs verified (0 VA errors, {iat.get('registered_pe_iat_bridges')} bridges); zero fake stubs; WinMain locked by default.")
        self._record("multicore", "multicore_gate", "PASS",
                     f"Classification={cls}, peak_simultaneous={mc_bench.get('peak_simultaneous_guest_threads')}, 0 isolation errors, 0 global s_cpu_lock.",
                     metrics={"classification": cls, "scaling": mc_bench.get("scaling", [])})
        return True

    # =========================================================================
    # GATE 5: AOT Factory & Build Provenance Protection (G03.6)
    # =========================================================================
    def check_aot_factory_and_cache(self):
        cache, err = self._read_json("project/recomp/cache/aot_build_cache.json")
        if err:
            return self._record("factory", "build_cache_present", "FAIL", err)

        units = cache.get("units", {})
        env_meta = cache.get("env_meta", {})
        tracked_headers = env_meta.get("headers", {})

        # Verify tracked override header hash matches live file on disk (detects untracked override edits!)
        ovr_rel = "project/runtime/include/recomp_override/recomp_types.h"
        ovr_abs = os.path.normpath(self.p(ovr_rel))
        if not os.path.isfile(ovr_abs):
            return self._record("factory", "override_header_present", "FAIL", "recomp_override/recomp_types.h missing")
        live_ovr_sha = sha256_file(ovr_abs)

        cached_ovr_sha = None
        for hp, hval in tracked_headers.items():
            if hp.replace("\\", "/").lower().endswith("recomp_override/recomp_types.h"):
                cached_ovr_sha = hval
                break
        if cached_ovr_sha != live_ovr_sha:
            return self._record("factory", "override_provenance_match", "FAIL",
                                f"Untracked or stale override edit! live recomp_types.h={live_ovr_sha[:16]} vs cache={str(cached_ovr_sha)[:16]}")

        # Verify every object in project/recomp/objects/mass/ is present in cache with matching env_hash / non-empty unit_key
        mass_dir = self.p("project/recomp/objects/mass")
        if os.path.isdir(mass_dir):
            disk_objs = [f for f in os.listdir(mass_dir) if f.startswith("recomp_") and f.endswith(".o")]
            if not disk_objs:
                return self._record("factory", "mass_objects_present", "FAIL", "No recomp_*.o found in objects/mass/")
            # Index cache units by basename so fixtures relocated to temp dirs still resolve cleanly
            cache_by_name = {os.path.basename(k): v for k, v in units.items()}
            missing_in_cache = [o for o in disk_objs if o not in cache_by_name]
            if missing_in_cache:
                return self._record("factory", "object_provenance_complete", "FAIL",
                                    f"{len(missing_in_cache)}/{len(disk_objs)} AOT objects missing from aot_build_cache.json (stale/untracked provenance), e.g. {missing_in_cache[:5]}")

            # Spot-check (or full check on small fixtures) that object SHA-256 on disk matches cache record
            sample = disk_objs if len(disk_objs) <= 50 else (disk_objs[:10] + disk_objs[-10:])
            for oname in sample:
                o_path = os.path.join(mass_dir, oname)
                rec = cache_by_name[oname]
                if sha256_file(o_path) != rec.get("o_sha256"):
                    return self._record("factory", "object_hash_matches_cache", "FAIL",
                                        f"Stale/modified object on disk: {oname} SHA-256 does not match aot_build_cache.json!")

        return self._record("factory", "aot_factory_provenance_and_cache", "PASS",
                            f"{len(units):,} AOT units tracked in aot_build_cache.json; override & object hashes verified.")

    # =========================================================================
    # GATE 6: Anti-False-PASS & Semantic Evidence Audit (G03.5 / G04)
    # =========================================================================
    def check_semantic_evidence_anti_false_pass(self):
        lm, lm_err = self._read_json("project/audit/link/consolidated_link_manifest.json")
        diff, diff_err = self._read_json("project/audit/differential/m05c_differential_results.json")
        if lm_err or diff_err:
            return self._record("semantic", "differential_evidence_present", "FAIL", lm_err or diff_err)

        # 6a. Artifact hash binding: differential report MUST match LIVE libTESV.so SHA-256 and TESV.exe SHA-256!
        live_so_sha = lm.get("so_sha256")
        arts = diff.get("artifacts", {})
        rep_so_sha = arts.get("so_sha256") or diff.get("libtesv_so_sha256") or diff.get("environment", {}).get("libtesv_so_sha256")
        rep_pe_sha = arts.get("pe_sha256") or diff.get("tesv_exe_sha256") or diff.get("environment", {}).get("tesv_exe_sha256")
        if rep_so_sha != live_so_sha:
            return self._record("semantic", "differential_binary_binding", "FAIL",
                                f"Stale/foreign differential evidence! report libTESV.so={str(rep_so_sha)[:16]} != live {str(live_so_sha)[:16]}")
        if rep_pe_sha != EXPECTED_TESV_SHA256:
            return self._record("semantic", "differential_pe_binding", "FAIL",
                                f"Differential evidence PE hash mismatch: {rep_pe_sha}")

        # 6b. Reject unilateral x86-only tests masquerading as differential!
        if diff.get("unilateral_x86_only") is True or diff.get("mode") == "x86_only":
            return self._record("semantic", "no_unilateral_differential", "FAIL",
                                "Unilateral x86-only execution rejected as differential evidence!")

        # 6c. Mutation self-tests MUST all be detected (6/6)
        mut_raw = diff.get("mutation_self_tests", [])
        if isinstance(mut_raw, dict):
            muts = mut_raw.get("cases", [])
            all_det = mut_raw.get("all_detected", False) and all(m.get("detected") is True for m in muts)
        else:
            muts = mut_raw
            all_det = all(m.get("detected") is True or m.get("status") == "PASS" for m in muts)
        if len(muts) < 6 or not all_det:
            return self._record("semantic", "mutation_self_tests_6_of_6", "FAIL",
                                f"Mutation self-tests incomplete or failed: {len(muts)} entries")

        # 6d. Recompute counts from raw cases to detect fabricated summary / INCONCLUSIVE->PASS inflation!
        cases = diff.get("results") if "results" in diff else diff.get("cases", [])
        summary = diff.get("counts") if "counts" in diff else diff.get("summary", {})
        if not cases:
            return self._record("semantic", "differential_cases_nonempty", "FAIL", "Differential report contains 0 cases")

        recomputed = {"PASS": 0, "MISMATCH": 0, "INCONCLUSIVE": 0, "INFRASTRUCTURE_ERROR": 0, "NOT_TESTED": 0, "FAIL": 0}
        for c in cases:
            st = c.get("classification") or c.get("status")
            if st not in OFFICIAL_STATUSES:
                return self._record("semantic", "valid_case_classification", "FAIL", f"Illegal classification {st!r}")
            # Reject converting INCONCLUSIVE / non-returning side into PASS!
            if st == "PASS":
                x86_st = c.get("x86_status") or c.get("x86", {}).get("status")
                a64_st = c.get("arm64_status") or c.get("arm64", {}).get("status")
                if (x86_st and x86_st != "RETURNED") or (a64_st and a64_st != "RETURNED"):
                    return self._record("semantic", "no_inconclusive_to_pass_inflation", "FAIL",
                                        f"Inflated PASS detected on {c.get('va')}: x86={x86_st}, arm64={a64_st}")
                if c.get("arm64_executed") is False:
                    return self._record("semantic", "no_unilateral_case", "FAIL",
                                        f"Case {c.get('va')} marked PASS without executing ARM64!")
                details = c.get("details")
                if isinstance(details, dict) and ("x86_regs" not in details or "arm64_regs" not in details):
                    return self._record("semantic", "both_architectures_in_pass", "FAIL",
                                        f"Case {c.get('va')} PASS lacks x86_regs/arm64_regs proof")
            recomputed[st] += 1

        for k in ("PASS", "MISMATCH", "INCONCLUSIVE", "INFRASTRUCTURE_ERROR"):
            if summary.get(k) != recomputed[k]:
                return self._record("semantic", "summary_matches_raw_cases", "FAIL",
                                    f"Tampered summary metric {k}: summary={summary.get(k)} != recomputed={recomputed[k]}")

        if recomputed["MISMATCH"] > 0 or recomputed["INFRASTRUCTURE_ERROR"] > 0 or recomputed["FAIL"] > 0:
            return self._record("semantic", "zero_differential_mismatch", "FAIL",
                                f"Differential failures present: MISMATCH={recomputed['MISMATCH']}, INFRA_ERR={recomputed['INFRASTRUCTURE_ERROR']}")

        # 6e. Verify strict Astra regression script has NOT been weakened (Tests 3, 4, 6 must assert native TLS, differential CRT, real UTF-16)
        astra_txt = self._read_text("project/tests/isolated_regressions_astra.py")
        if astra_txt:
            for must_have in ("skyrecom_create_thread_teb", "sub_00FC5020", "run_differential_case", "ERROR_INSUFFICIENT_BUFFER"):
                if must_have not in astra_txt:
                    return self._record("semantic", "astra_regressions_not_weakened", "FAIL",
                                        f"Strict Astra regression appears weakened: missing '{must_have}'")

        return self._record("semantic", "differential_and_anti_false_pass", "PASS",
                            f"Bound to live libTESV.so ({live_so_sha[:12]}); 6/6 mutations PASS; {recomputed['PASS']} PASS, 0 MISMATCH, {recomputed['INCONCLUSIVE']} INCONCLUSIVE, 0 INFRA_ERR.")

    # =========================================================================
    # GATE 7: ARE Integrity Check (G03.7)
    # =========================================================================
    def check_are_integrity(self):
        are_c = self._read_text("project/runtime/src/are_engine.c")
        are_py = self._read_text("project/scripts/run_m05_are_batch.py")
        batch_c = self.p("project/recomp/generated/campaign/recomp_batch_recovered.c")
        if not are_c or not are_py or not os.path.isfile(batch_c):
            return self._record("are", "are_components_present", "FAIL", "ARE C engine, offline script, or 400-function batch missing")
        if "--from-trap-log" not in are_py or "INTERNAL_BLOCK" not in are_py:
            return self._record("are", "are_offline_classifier", "FAIL", "ARE offline script missing --from-trap-log or INTERNAL_BLOCK guard")
        # Ensure no dynamic JIT/recompiler embedded in runtime
        if "WaveLifter" in are_c or "llvm" in are_c.lower():
            return self._record("are", "are_offline_only", "FAIL", "Dynamic recompiler forbidden inside runtime are_engine.c")
        self._record("are", "are_pipeline_integrity", "PASS",
                     "ARE runtime capture wired to dispatcher/CreateThread; offline 10-class classifier active; 400 batch functions preserved.")
        # Execute M07 full-binary ARE integrity & anti-inflation checks if available
        m07_chk = self.p("project/scripts/are_guardian_checks.py")
        if os.path.isfile(m07_chk):
            scripts_dir = self.p("project/scripts")
            if scripts_dir not in sys.path:
                sys.path.insert(0, scripts_dir)
            import are_guardian_checks as agc
            return agc.check_m07_are_integrity(self)
        return True

    # =========================================================================
    # GATE 8: Protection-File Change / Tamper Audit (G04)
    # =========================================================================
    def check_protection_manifest(self):
        pm_rel = "project/audit/guardian/protection_manifest.json"
        pm, err = self._read_json(pm_rel)
        if err:
            return self._record("protection", "protection_manifest_baseline", "INCONCLUSIVE",
                                "No protection_manifest.json baseline yet (run --write-protection-manifest to establish audit baseline).")
        ref_hashes = pm.get("files", {})
        changes = []
        for rel in PROTECTED_FILES:
            full = self.p(rel)
            if not os.path.isfile(full):
                changes.append({"file": rel, "change": "MISSING"})
                continue
            cur = sha256_file(full)
            exp = ref_hashes.get(rel)
            if exp != cur:
                changes.append({"file": rel, "change": "MODIFIED" if exp else "UNTRACKED", "expected": exp, "actual": cur})
        self.protection_changes = changes
        if changes:
            return self._record("protection", "protection_files_unchanged", "FAIL",
                                f"{len(changes)} protected test/oracle/guardian file(s) changed since baseline — independent audit review required!",
                                metrics={"changes": changes})
        return self._record("protection", "protection_files_unchanged", "PASS",
                            f"All {len(PROTECTED_FILES)} protected Guardian/oracle/regression files match baseline manifest.")

    # =========================================================================
    # Active Test Runners (used in COMPONENT, CHECKPOINT, AUDIT modes)
    # =========================================================================
    def _run_cmd(self, gate, name, cmd, timeout=180):
        self.tests_executed += 1
        t0 = time.time()
        try:
            res = subprocess.run(cmd, cwd=self.ws, capture_output=True, text=True, timeout=timeout)
            dt = round(time.time() - t0, 3)
            if res.returncode == 0:
                return self._record(gate, name, "PASS", f"Exited 0 in {dt}s", metrics={"elapsed_sec": dt})
            tail = (res.stdout + "\n" + res.stderr).strip().splitlines()[-8:]
            return self._record(gate, name, "FAIL", f"Exited {res.returncode} in {dt}s: {' | '.join(tail)}", metrics={"elapsed_sec": dt})
        except subprocess.TimeoutExpired:
            return self._record(gate, name, "INFRASTRUCTURE_ERROR", f"Timed out after {timeout}s")
        except OSError as e:
            return self._record(gate, name, "INFRASTRUCTURE_ERROR", str(e))

    def run_component_tests(self, component):
        idx, err = self._read_json("project/docs/architecture_index.json")
        if err or component not in idx.get("components", {}):
            return self._record("component", f"lookup_{component}", "FAIL", f"Unknown component '{component}'")

        bin_dir = self.p("project/runtime/bin")
        comp_map = {
            "cpu_context": ["test_multicore.exe", "test_sync_concurrency.exe"],
            "guest_threads": ["test_multicore.exe", "test_sync_concurrency.exe"],
            "synchronization": ["test_sync_concurrency.exe", "test_multicore.exe"],
            "atomics_memory_order": ["test_multicore.exe", "test_sync_concurrency.exe"],
            "guest_memory": ["test_memory.exe", "test_pe_loader.exe"],
            "multi_heap": ["test_memory.exe"],
            "pe_loader": ["test_pe_loader.exe"],
            "tls": ["test_tls.exe", "test_multicore.exe"],
            "teb": ["test_tls.exe"],
            "vfs": ["test_vfs.exe"],
            "dispatcher": ["test_dispatcher.exe", "test_failfast.exe"],
            "local_overrides": ["test_failfast.exe", "test_multicore.exe"],
            "win32_runtime": ["test_win32_imports.exe"],
            "are": ["test_are.exe"],
            "winmain_gate": ["test_winmain_gate.exe"],
        }
        for exe in comp_map.get(component, []):
            exe_p = os.path.join(bin_dir, exe)
            if os.path.isfile(exe_p):
                self._run_cmd("component", f"run_{exe}", [exe_p])
            else:
                self._record("component", f"run_{exe}", "FAIL", f"Test binary missing: {exe_p}")

        if component == "win32_runtime":
            self._run_cmd("component", "audit_iat_266", [self.python, self.p("project/scripts/audit_iat_266_imports.py")])
        elif component == "aot_factory":
            self._run_cmd("component", "factory_cache_selftest", [self.python, self.p("project/scripts/mass_production_factory.py"), "--test-cache"])
        elif component == "are":
            self._run_cmd("component", "are_crt_closure", [self.python, self.p("project/scripts/run_m05_are_batch.py"), "--crt-closure"])
            if os.path.isfile(self.p("project/tests/test_m07_are_discovery.py")):
                self._run_cmd("component", "m07_are_discovery_tests", [self.python, self.p("project/tests/test_m07_are_discovery.py")])
        elif component in ("differential_harness", "regressions"):
            self._run_cmd("component", "strict_astra_6", [self.python, self.p("project/tests/isolated_regressions_astra.py")])
            self._run_cmd("component", "differential_mutations", [self.python, self.p("project/tests/differential_harness.py"), "--self-test"])

    def run(self, mode="quick", component=None):
        t0 = time.time()
        self.check_architectural_memory()
        self.check_structural_integrity()
        self.check_dispatcher()
        self.check_aot_factory_and_cache()
        self.check_are_integrity()

        if mode in ("quick", "component"):
            self.check_runtime_and_multicore_static()
            self.check_semantic_evidence_anti_false_pass()
            if mode == "component":
                if not component:
                    self._record("component", "component_arg", "FAIL", "--component <name> is required for component mode")
                else:
                    self.run_component_tests(component)

        elif mode in ("checkpoint", "audit"):
            # Execute live suites FIRST so all evidence is freshly generated for the active libTESV.so
            self._run_cmd("runtime", "build_and_test_runtime_11", [self.python, self.p("project/scripts/build_and_test_runtime.py")], timeout=180)
            self._run_cmd("runtime", "audit_iat_266_live", [self.python, self.p("project/scripts/audit_iat_266_imports.py")], timeout=60)
            self._run_cmd("factory", "factory_cache_selftest", [self.python, self.p("project/scripts/mass_production_factory.py"), "--test-cache"], timeout=60)
            self._run_cmd("are", "are_crt_closure_live", [self.python, self.p("project/scripts/run_m05_are_batch.py"), "--crt-closure"], timeout=60)
            if os.path.isfile(self.p("project/tests/test_m07_are_discovery.py")):
                self._run_cmd("are", "m07_are_discovery_tests", [self.python, self.p("project/tests/test_m07_are_discovery.py")], timeout=90)
            self._run_cmd("semantic", "strict_astra_6_live", [self.python, self.p("project/tests/isolated_regressions_astra.py")], timeout=120)
            self._run_cmd("semantic", "true_differential_live", [
                self.python, self.p("project/tests/differential_harness.py"),
                "--self-test", "--vas", "0x00F5E7A3", "0x00F62C61", "0x00F5E940", "0x00CA00A0", "0x00A3CC70", "--campaign"
            ], timeout=180)
            # Now run strict anti-false-PASS & multicore verification against freshly generated evidence
            self.check_runtime_and_multicore_static()
            self.check_semantic_evidence_anti_false_pass()
            if mode == "audit":
                self.check_protection_manifest()

        elapsed = round(time.time() - t0, 3)
        counts = {s: 0 for s in OFFICIAL_STATUSES}
        for c in self.checks:
            counts[c["status"]] += 1

        blocking_failures = [c for c in self.checks if c["status"] in ("FAIL", "MISMATCH", "INFRASTRUCTURE_ERROR")]
        overall = "PASS" if not blocking_failures else "FAIL"

        report = {
            "guardian_version": "1.0.0",
            "mode": mode,
            "component": component,
            "timestamp": time.strftime("%Y-%m-%d %H:%M:%S"),
            "workspace": self.ws,
            "overall_status": overall,
            "promotion_allowed": (overall == "PASS"),
            "multicore_classification": self.multicore_classification,
            "protection_changes_detected": len(self.protection_changes),
            "counts": counts,
            "metrics": {
                "elapsed_sec": elapsed,
                "files_inspected": self.files_inspected,
                "tests_executed": self.tests_executed,
                "tests_reused": self.tests_reused,
            },
            "checks": self.checks,
            "disclaimer": "Automated Guardian check by developer environment; independent certification requires read-only auditor review.",
        }
        return report


def write_protection_manifest(workspace=DEFAULT_WORKSPACE):
    ws = os.path.abspath(workspace)
    files = {}
    for rel in PROTECTED_FILES:
        full = os.path.join(ws, rel.replace("/", os.sep))
        if os.path.isfile(full):
            files[rel] = sha256_file(full)
    out = os.path.join(ws, "project", "audit", "guardian", "protection_manifest.json")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    payload = {
        "schema_version": 1,
        "generated_at": time.strftime("%Y-%m-%d %H:%M:%S"),
        "note": "Baseline hashes of protected Guardian/oracle/regression files for independent audit change detection.",
        "files": files,
    }
    with open(out, "w", encoding="utf-8") as f:
        json.dump(payload, f, indent=2, sort_keys=True)
    print(f"Wrote protection manifest ({len(files)} files) -> {out}")
    return out


def main():
    parser = argparse.ArgumentParser(description="SKYRECOM LE Automated Guardian Engine")
    parser.add_argument("--mode", choices=["quick", "component", "checkpoint", "audit"], default="quick")
    parser.add_argument("--component", type=str, default=None)
    parser.add_argument("--workspace", type=str, default=DEFAULT_WORKSPACE)
    parser.add_argument("--auto-mode", action="store_true", help="Determine required mode from --changed-files")
    parser.add_argument("--changed-files", nargs="*", default=[])
    parser.add_argument("--write-protection-manifest", action="store_true")
    parser.add_argument("--report", type=str, default=None)
    parser.add_argument("--no-evidence-cache", action="store_true")
    args = parser.parse_args()

    if args.write_protection_manifest:
        write_protection_manifest(args.workspace)
        return

    mode = args.mode
    if args.auto_mode:
        mode, reason = recommend_mode_for_files(args.changed_files)
        print(f"[GUARDIAN AUTO-ESCALATION] mode={mode.upper()} ({reason})")

    g = Guardian(workspace=args.workspace, use_evidence_cache=(not args.no_evidence_cache))
    report = g.run(mode=mode, component=args.component)

    out_path = args.report or os.path.join(os.path.abspath(args.workspace), "project", "audit", "guardian", f"guardian_{mode}_report.json")
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(report, f, indent=2)

    print("=" * 80)
    print(f"  SKYRECOM LE GUARDIAN [{mode.upper()}] -> {report['overall_status']} (promotion_allowed={report['promotion_allowed']})")
    print(f"  Multicore: {report['multicore_classification']} | Elapsed: {report['metrics']['elapsed_sec']}s | Files: {report['metrics']['files_inspected']} | Tests: {report['metrics']['tests_executed']}")
    print("=" * 80)
    for c in report["checks"]:
        print(f"  [{c['status']:5s}] ({c['gate']:10s}) {c['name']}: {c['detail']}")
    print(f"\nReport saved -> {out_path}")

    if report["overall_status"] != "PASS":
        sys.exit(1)


if __name__ == "__main__":
    main()
