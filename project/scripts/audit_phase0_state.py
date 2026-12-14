import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import json
import hashlib
import subprocess

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')
PCRECOMP_DIR = _os.path.join(_SKYRECOM_WS, 'tools', 'pcrecomp')
MASS_OBJ_DIR = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'objects', 'mass')
CHECKPOINT_DIR = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'checkpoints')
MANIFEST_DIR = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'manifests')
DISCOVERY_DIR = _os.path.join(_SKYRECOM_WS, 'project', 'discovery')
OUT_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'state_inventory', 'inventory_manifest.json')

def sha256_file(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        while chunk := f.read(65536):
            h.update(chunk)
    return h.hexdigest()

def main():
    print("Collecting Phase 0 State Inventory...")
    pe_sha = sha256_file(PE_PATH)
    pe_size = os.path.getsize(PE_PATH)
    
    # Git upstream check
    res_git = subprocess.run(["git", "-C", PCRECOMP_DIR, "log", "-1", "--format=%H|%cd|%s"], capture_output=True, text=True)
    git_status = subprocess.run(["git", "-C", PCRECOMP_DIR, "status", "-s"], capture_output=True, text=True)
    
    # Inventory discovery catalogs
    discovery_files = {}
    for root, dirs, files in os.walk(DISCOVERY_DIR):
        for f in files:
            p = os.path.join(root, f)
            rel = os.path.relpath(p, DISCOVERY_DIR).replace("\\", "/")
            discovery_files[rel] = {
                "size": os.path.getsize(p),
                "sha256": sha256_file(p)
            }
            
    # Checkpoints
    checkpoints = {}
    for f in os.listdir(CHECKPOINT_DIR):
        p = os.path.join(CHECKPOINT_DIR, f)
        checkpoints[f] = {
            "size": os.path.getsize(p),
            "sha256": sha256_file(p)
        }
        
    # Objects
    objects = os.listdir(MASS_OBJ_DIR) if os.path.exists(MASS_OBJ_DIR) else []
    
    inventory = {
        "pe": {
            "path": PE_PATH,
            "size": pe_size,
            "sha256": pe_sha
        },
        "pcrecomp": {
            "commit_info": res_git.stdout.strip(),
            "working_copy_clean": (len(git_status.stdout.strip()) == 0)
        },
        "discovery_catalogs": discovery_files,
        "checkpoints": checkpoints,
        "mass_objects_count": len(objects)
    }
    
    with open(OUT_JSON, "w", encoding="utf-8") as f:
        json.dump(inventory, f, indent=2)
        
    print(f"State inventory saved to {OUT_JSON}")
    print(f"PE SHA-256: {pe_sha}")
    print(f"PCRecomp Clean: {inventory['pcrecomp']['working_copy_clean']}, Objects Count: {len(objects)}")

if __name__ == "__main__":
    main()
