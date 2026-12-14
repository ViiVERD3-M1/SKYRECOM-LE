"""Offline SAR: inspect installation resources, correlate runtime/hostlab/ARM64 evidence, and query issue history."""
import argparse
import configparser
import hashlib
import json
import re
import sqlite3
import struct
import zlib
from pathlib import Path

PROJECT = Path(__file__).resolve().parents[1]
DEFAULT_GAME = PROJECT.parent / "The Elder Scrolls V Skyrim - Legendary Edition"
SO = PROJECT / "recomp/link/libTESV.so"
LIMIT = 16 << 20


def digest(path):
    with path.open("rb") as fp:
        return hashlib.file_digest(fp, "sha256").hexdigest()


def exact(fp, count):
    if not 0 <= count <= LIMIT:
        raise ValueError(f"unsupported record length {count}")
    data = fp.read(count)
    if len(data) != count:
        raise ValueError("truncated BSA record")
    return data


def bsa_member(path, wanted):
    with path.open("rb") as fp:
        magic, version, offset, flags, folders, files, dir_bytes, name_bytes, _ = struct.unpack("<4s8I", exact(fp, 36))
        if (magic, version) != (b"BSA\0", 104) or flags & 3 != 3:
            raise ValueError("expected LE v104 archive with named files and directories")
        fp.seek(offset)
        directory = list(struct.iter_unpack("<QII", exact(fp, folders * 16)))
        if sum(count for _, count, _ in directory) != files or files * 16 > LIMIT:
            raise ValueError("inconsistent or unsupported BSA file count")
        records = []
        name_total = 0
        for _, count, block in directory:
            if fp.tell() != block - name_bytes:
                raise ValueError("invalid BSA directory offset")
            length = exact(fp, 1)[0]
            folder = exact(fp, length)
            if not folder.endswith(b"\0"):
                raise ValueError("unterminated BSA folder")
            name_total += length
            prefix = folder[:-1].decode("cp1252").replace("\\", "/").lower()
            for _, size, pos in struct.iter_unpack("<QII", exact(fp, 16 * count)):
                records.append((prefix, size, pos))
        if name_total != dir_bytes:
            raise ValueError("invalid folder name table length")
        names = exact(fp, name_bytes).split(b"\0")
        if len(names) != files + 1 or names[-1]:
            raise ValueError("invalid filename table")
        payload_start = fp.tell()
        for (folder, size, pos), name in zip(records, names):
            if (folder + "/" + name.decode("cp1252")).lower() != wanted:
                continue
            length = size & 0x3fffffff
            if pos < payload_start or pos + length > path.stat().st_size:
                raise ValueError("member offset outside archive payload")
            fp.seek(pos)
            payload = exact(fp, length)
            stored_sha = hashlib.sha256(payload).hexdigest()
            if flags & 0x100:
                if not payload or 1 + payload[0] > len(payload):
                    raise ValueError("truncated embedded filename")
                payload = payload[1 + payload[0]:]
            compressed = bool(flags & 4) != bool(size & (1 << 30))
            if compressed:
                if len(payload) < 4:
                    raise ValueError("truncated compression header")
                expected = int.from_bytes(payload[:4], "little")
                if expected > LIMIT:
                    raise ValueError("member exceeds inspection budget")
                inflater = zlib.decompressobj()
                payload = inflater.decompress(payload[4:], expected + 1)
                if len(payload) != expected or not inflater.eof or inflater.unused_data:
                    raise ValueError("invalid compressed member")
            return dict(archive=path.name, offset=pos, stored_size=length,
                        size=len(payload), compressed=compressed,
                        stored_sha256=stored_sha, sha256=hashlib.sha256(payload).hexdigest(), archive_sha256=digest(path))
    return None


def resource(game, ini, member):
    config = configparser.ConfigParser(interpolation=None, strict=False)
    with ini.open(encoding="cp1252") as fp:
        config.read_file(fp)
    section = next((name for name in config.sections() if name.lower() == "archive"), None)
    if not section or not config.get(section, "sResourceArchiveList", fallback="").strip():
        return "ARCHIVE_LIST_MISSING", dict(ini=str(ini))
    data = game / "Data"
    archives = {p.name.lower(): p for p in data.glob("*") if p.is_file()}
    member = member.replace("\\", "/").lower()
    matches, missing, checked = [], [], []
    for key in ("sResourceArchiveList", "sResourceArchiveList2"):
        for name in config.get(section, key, fallback="").split(","):
            name = name.strip()
            if not name or name.lower() in checked:
                continue
            checked.append(name.lower())
            if name.lower() not in archives:
                missing.append(name)
                continue
            hit = bsa_member(archives[name.lower()], member)
            if hit:
                matches.append(hit)
    kind = "ARCHIVE_MISSING" if missing else "ARCHIVE_MEMBER_READ" if matches else "ARCHIVE_MEMBER_ABSENT"
    return kind, dict(ini=str(ini), ini_sha256=digest(ini), member=member,
                      configured=checked, absent_archives=missing, matches=matches)


def verify_arm64_reads(game, matches):
    from run_m06_arm64_lab import Arm64LabRunner
    lab = Arm64LabRunner(game_dir=str(game.resolve()))
    lab.load_elf_and_setup()
    root = lab.write_cstr(lab.alloc_host(1024), game.resolve().as_posix())
    if lab.call_c("skyrecom_vfs_init", [root]) != 0:
        raise RuntimeError("ARM64 VFS initialization failed")
    for hit in matches:
        path = "C:\\Data\\" + hit["archive"]
        ptr = lab.write_cstr(lab.alloc_host(1024), path)
        handle = lab.call_c("skyrecom_create_file_a", [ptr, 0x80000000, 1, 0, 3, 0, 0])
        if handle & 0xffffffff == 0xffffffff:
            raise RuntimeError(f"ARM64 CreateFileA failed: {path}")
        try:
            offset = hit["offset"]
            hi = lab.alloc_host(8)
            lab.write_u32(hi, offset >> 32)
            pos = lab.call_c("skyrecom_set_file_pointer", [handle, offset & 0xffffffff, hi, 0])
            if (lab.read_u32(hi) << 32 | (pos & 0xffffffff)) != offset:
                raise RuntimeError(f"ARM64 seek failed: {path}")
            size = hit["stored_size"]
            buf = lab.alloc_host(size)
            if not lab.call_c("skyrecom_read_file", [handle, buf, size, hi, 0]) or lab.read_u32(hi) != size:
                raise RuntimeError(f"ARM64 short read: {path}")
            result = hashlib.sha256(lab.uc.mem_read(buf, size)).hexdigest()
            if result != hit["stored_sha256"]:
                raise RuntimeError(f"ARM64 member bytes differ: {path}")
            hit["arm64_vfs_stored_sha256"] = result
        finally:
            lab.call_c("skyrecom_close_handle", [handle])


def classify(source, record, binding):
    if source == "guardian":
        if "checks" not in record or "overall_status" not in record:
            raise ValueError("expected Guardian report")
        return "GUARDIAN_" + record["overall_status"], {"checks": [
            c for c in record["checks"] if c.get("status") in ("FAIL", "MISMATCH", "INFRASTRUCTURE_ERROR")]}
    if source == "monitor":
        if "stage" not in record or "are_last_class" not in record:
            raise ValueError("expected Live Monitor snapshot")
        return "MONITOR_" + record["are_last_class"], record
    observed = record.get("binding", {})
    if not observed.get("runner_sha256") or any(observed.get(k) != v for k, v in binding.items()):
        return "UNBOUND_LAB", {"observed_binding": observed}
    fatal = record.get("fatal_error") or {}
    fault = record.get("unmapped_fault") or {}
    if record.get("initialization_error"):
        kind = "LAB_INIT_ERROR"
    elif fatal:
        kind = fatal["type"]
    elif fault:
        kind = fault["kind"]
    elif record.get("exception"):
        kind = "LAB_EXCEPTION"
    elif record.get("thread_create_requests"):
        kind = "LAB_THREAD_BOUNDARY"
    elif record.get("instruction_limit_hit"):
        kind = "LAB_INSTRUCTION_LIMIT"
    elif record.get("exited"):
        kind = "LAB_EXIT"
    elif record.get("winmain_blocked"):
        kind = "WINMAIN_GATE"
    else:
        kind = "LAB_STOP"
    detail = {k: v for k, v in record.items() if k not in ("iat_call_sequence_head", "iat_call_sequence_tail", "iat_call_counts")}
    guest = record.get("regs", {}).get("cur_func")
    if guest or kind == "UNRESOLVED_TARGET":
        from run_m05_are_batch import AreOfflineAnalyzer
        analyzer = AreOfflineAnalyzer()
        if guest:
            va = int(guest, 16)
            if va in analyzer.so_funcs:
                code = analyzer.read_guest_bytes(va, 16)
                detail["guest_function"] = dict(symbol=f"sub_{va:08X}", entry_bytes=code.hex(),
                                                dispatch_registered=va in analyzer.dispatched_funcs)
        if kind == "UNRESOLVED_TARGET":
            detail["are"] = analyzer.classify_target(int(fatal["target_va"], 16))
    return kind, detail


def load_iat_map():
    iat_path = PROJECT / "audit/runtime/iat_266_imports_catalog.json"
    if not iat_path.is_file():
        return {}
    cat = json.loads(iat_path.read_text(encoding="utf-8-sig"))
    out = {}
    for entry in cat.get("imports", []):
        va = entry.get("iat_va", "").lower()
        if va:
            out[va] = f"{entry.get('dll')}!{entry.get('name')} ({entry.get('classification')})"
    return out


def analyze_hostlab(text):
    iat_map = load_iat_map()
    detail = {
        "events": [],
        "icalls_resolved": [],
        "enter_trace": [],
        "d3d9_snap": None,
        "win_snap": None,
        "cur_func": None,
        "guest_va": None,
        "target_va": None,
    }
    kind = "HOSTLAB_UNKNOWN"
    for line in text.splitlines():
        s = line.strip()
        if not s:
            continue
        if s.startswith("[SKYRECOM:") or s.startswith("[M06-LAB:"):
            detail["events"].append(s)
        if "[D3D9_SNAP]" in s:
            detail["d3d9_snap"] = s
        if "[WIN_SNAP]" in s:
            detail["win_snap"] = s
        m_fatal = re.search(r"\[M06-LAB:FATAL\]\s+target=(0x[0-9A-Fa-f]+)\s+caller=(0x[0-9A-Fa-f]+).*?class=(\S+)", s)
        if m_fatal:
            kind = "UNRESOLVED_TARGET"
            detail["target_va"] = m_fatal.group(1)
            detail["caller_va"] = m_fatal.group(2)
            detail["are_class"] = m_fatal.group(3)
        m_crash = re.search(r"\[M06-LAB:CRASH\]\s+exception=(0x[0-9A-Fa-f]+).*?guest_va=(?:\([^)]*\)\s*)?(0x[0-9A-Fa-f]+)", s)
        if m_crash:
            kind = "HOST_EXCEPTION"
            detail["exception_code"] = m_crash.group(1)
            detail["guest_va"] = m_crash.group(2)
        if "[M06-LAB:TIMEOUT]" in s:
            kind = "HOST_TIMEOUT"
        m_exit = re.search(r"\[M06-LAB:GUEST_EXIT\]\s+api=(\S+)\s+exit_code=(\d+)", s)
        if m_exit and kind == "HOSTLAB_UNKNOWN":
            kind = "HOST_GUEST_EXIT"
            detail["exit_api"] = m_exit.group(1)
            detail["exit_code"] = int(m_exit.group(2))
        m_ctx = re.search(r"cur_func=(0x[0-9A-Fa-f]+)", s)
        if m_ctx:
            detail["cur_func"] = m_ctx.group(1)
        m_ic = re.match(r"^(0x[0-9A-Fa-f]+)\s+<-\s+(0x[0-9A-Fa-f]+)$", s)
        if m_ic:
            tgt, caller = m_ic.group(1).lower(), m_ic.group(2)
            detail["icalls_resolved"].append({
                "target": m_ic.group(1),
                "caller": caller,
                "iat": iat_map.get(tgt),
            })
        if "enter_trace" not in s and re.fullmatch(r"(?:0x[0-9A-Fa-f]+\s*)+", s):
            detail["enter_trace"].extend(s.split())
    if "Failed to initialize renderer" in text:
        kind = "RENDERER_INIT_BLOCKED"
    if "Shader package file %s is corrupted" in text and "SHADERSFX/Shaders%03d.fxp" in text:
        kind = "SHADER_PACKAGE_CORRUPTED_OR_MISSING"
        detail["diagnosis"] = (
            "TESV 1.9.32.0 (0x00C747CF) requires SHADERSFX/Shaders002.fxp from Data/Update.bsa; "
            "when absent, 0x00CBDFF0 leaves stack pointer as vs_count and spins until SmallBlockAllocator OOM (0x00A4E8B0)."
        )
    for preboot_code in ("PERMISSION_DENIED", "VERSION_MISMATCH", "BSA_MOUNT_FAILED", "PATH_RESOLUTION_ERROR", "FILE_MISSING"):
        if f"[{preboot_code}]" in text:
            kind = f"PREBOOT_{preboot_code}"
            detail["preboot_validation_error"] = preboot_code
            break

    try:
        from run_m05_are_batch import AreOfflineAnalyzer
        analyzer = AreOfflineAnalyzer()
        if detail["target_va"]:
            detail["are"] = analyzer.classify_target(int(detail["target_va"], 16))
        if detail["cur_func"]:
            va = int(detail["cur_func"], 16)
            if va in analyzer.so_funcs:
                detail["guest_function"] = {
                    "symbol": f"sub_{va:08X}",
                    "entry_bytes": analyzer.read_guest_bytes(va, 16).hex(),
                    "dispatch_registered": va in analyzer.dispatched_funcs,
                }
    except Exception as exc:
        detail["are_note"] = str(exc)
    detail["icalls_resolved"] = detail["icalls_resolved"][-16:]
    detail["enter_trace"] = detail["enter_trace"][-24:]
    return kind, detail


def print_history(db_path, limit):
    if not db_path.is_file():
        print("No SAR database yet:", db_path)
        return
    with sqlite3.connect(db_path) as db:
        rows = db.execute("SELECT issue, record FROM observations ORDER BY rowid DESC LIMIT ?", (limit,)).fetchall()
    print(f"SAR history ({len(rows)} latest rows in {db_path.name}):")
    for issue, rec_raw in rows:
        rec = json.loads(rec_raw)
        det = rec.get("details", {})
        loc = det.get("cur_func") or (det.get("regs") or {}).get("cur_func") or det.get("stop_pc") or det.get("member") or "-"
        sha = (rec.get("inspected_build") or {}).get("libtesv_sha256", "")[:12]
        print(f"  {issue[:12]} | {rec.get('source'):8s} | {rec.get('classification'):22s} | loc={loc} | lib={sha}")


def analyze_snapshot(record):
    req = int(record.get("req_size", 0))
    s_free = int(record.get("sba_free", 0))
    s_dec = int(record.get("sba_decommit", 0))
    s_busy = int(record.get("sba_busy", 0))
    h_max = int(record.get("heap0_max", 0))
    h_com = int(record.get("heap0_commit", 0))
    h_used = int(record.get("heap0_used", 0))
    if s_free == 0 and s_dec == 0 and s_busy == 4096:
        kind = "SMALLBLOCK_POOL_EXHAUSTED"
    elif req > 0x10000000 or req == 0:
        kind = "OOM_ANOMALOUS_REQUEST_SIZE"
    elif h_max and h_used + req > h_max:
        kind = "DEFAULTHEAP_EXHAUSTED"
    else:
        kind = "OOM_RETRY_LOOP"
    return kind, dict(record, heap0_free_est=max(0, h_max - h_used))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", choices=["resource", "lab", "monitor", "guardian", "hostlab", "snapshot", "history"])
    parser.add_argument("--input", type=Path, help="Canonical JSON/log evidence, or Skyrim.ini for resource inspection")
    parser.add_argument("--game", type=Path, default=DEFAULT_GAME)
    parser.add_argument("--verify-vfs", action="store_true", help="Read matching stored bytes through the consolidated ARM64 runtime")
    parser.add_argument("--member", default="Interface/Controls/PC/ControlMap.txt")
    parser.add_argument("--limit", type=int, default=20, help="Max history entries")
    parser.add_argument("--db", type=Path, default=PROJECT / "audit/runtime/sar.sqlite3")
    args = parser.parse_args()
    if args.source == "history":
        print_history(args.db, args.limit)
        return
    binding = {"pe_sha256": digest(DEFAULT_GAME / "TESV.exe.unpacked.exe"), "libtesv_sha256": digest(SO)}
    if args.source == "resource":
        path = args.input or args.game / "Skyrim_default.ini"
        kind, detail = resource(args.game, path, args.member)
        if args.verify_vfs and detail.get("matches"):
            detail["runner_sha256"] = digest(PROJECT / "scripts/run_m06_arm64_lab.py")
            try:
                verify_arm64_reads(args.game, detail["matches"])
            except RuntimeError as err:
                kind = "ARM64_VFS_PROBE_FAILED"
                detail["error"] = str(err)
    elif args.source == "hostlab":
        path = args.input
        if not path:
            parser.error("--input required")
        kind, detail = analyze_hostlab(path.read_text(encoding="utf-8-sig", errors="replace"))
    elif args.source == "snapshot":
        path = args.input
        if not path:
            parser.error("--input required")
        kind, detail = analyze_snapshot(json.loads(path.read_text(encoding="utf-8-sig")))
    else:
        path = args.input
        if not path:
            parser.error("--input required")
        kind, detail = classify(args.source, json.loads(path.read_text(encoding="utf-8-sig")), binding)
    # An unbound Monitor or Guardian snapshot is an observation, not a claim about this ELF.
    evidence = dict(source=args.source, classification=kind, evidence_sha256=digest(path),
                    sar_sha256=digest(Path(__file__)), inspected_build=binding, details=detail)
    signature = [args.source, kind, detail.get("member"), detail.get("cur_func") or detail.get("regs", {}).get("cur_func"),
                 detail.get("fatal_error") or detail.get("target_va"),
                 detail.get("guest_va") or (detail.get("unmapped_fault", {}) or {}).get("guest_va"),
                 detail.get("are_last_target_va"), detail.get("stage"), binding]
    issue = hashlib.sha256(json.dumps(signature, sort_keys=True).encode()).hexdigest()
    with sqlite3.connect(args.db) as db:
        db.execute("CREATE TABLE IF NOT EXISTS observations (issue TEXT, evidence TEXT, record TEXT NOT NULL, PRIMARY KEY(issue,evidence))")
        serialized = json.dumps(evidence, sort_keys=True, ensure_ascii=False)
        key = hashlib.sha256(serialized.encode()).hexdigest()
        db.execute("INSERT OR IGNORE INTO observations VALUES (?,?,?)", (issue, key, serialized))
    print(json.dumps(dict(issue=issue, **evidence), indent=2))


if __name__ == "__main__":
    main()
