import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import json
d = json.load(open(_os.path.join(_SKYRECOM_WS, 'project', 'audit', 'differential', 'm04f_differential_results.json')))
for r in d["results"]:
    if r["status"] == "INFRASTRUCTURE_ERROR":
        print(r)
