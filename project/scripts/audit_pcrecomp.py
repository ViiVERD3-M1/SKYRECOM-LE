import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import json

PCRECOMP_DIR = _os.path.join(_SKYRECOM_WS, 'tools', 'pcrecomp')

def audit_pcrecomp():
    inventory = {
        "root": PCRECOMP_DIR,
        "directories": {},
        "python_modules": [],
        "tools_found": {},
        "docs": []
    }
    
    for root, dirs, files in os.walk(PCRECOMP_DIR):
        rel_dir = os.path.relpath(root, PCRECOMP_DIR)
        if ".git" in rel_dir:
            continue
        inventory["directories"][rel_dir] = {
            "dirs": dirs,
            "files": files
        }
        for f in files:
            if f.endswith(".py"):
                mod_path = os.path.normpath(os.path.join(rel_dir, f)).replace("\\", "/")
                inventory["python_modules"].append(mod_path)
            elif f.endswith(".md"):
                doc_path = os.path.normpath(os.path.join(rel_dir, f)).replace("\\", "/")
                inventory["docs"].append(doc_path)
                
    # Check specific tool categories
    tools_dir = os.path.join(PCRECOMP_DIR, "tools")
    if os.path.exists(tools_dir):
        for item in os.listdir(tools_dir):
            item_path = os.path.join(tools_dir, item)
            if os.path.isdir(item_path):
                contents = os.listdir(item_path)
                inventory["tools_found"][item] = contents
                
    out_file = _os.path.join(_SKYRECOM_WS, 'project', 'analysis', 'pcrecomp', 'pcrecomp_inventory.json')
    with open(out_file, "w", encoding="utf-8") as f:
        json.dump(inventory, f, indent=2)
        
    print(f"Audited PCRecomp: {len(inventory['python_modules'])} Python modules, {len(inventory['tools_found'])} tool subdirs.")
    for k, v in inventory["tools_found"].items():
        print(f"  - tools/{k}: {v[:5]} (total {len(v)} files)")

if __name__ == "__main__":
    audit_pcrecomp()
