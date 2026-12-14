# SKYRECOM LE — WINDOWS TO ANDROID PATH MAPPING SPECIFICATION
**Revision:** 1.0  
**Date:** 2026-11-23  
**Status:** Certified Architecture

---

## 1. Principles & User Root Containment
- **User Root Selection:** The Android application utilizes Storage Access Framework (`ACTION_OPEN_DOCUMENT_TREE`) to allow the user to select the root folder containing legitimate Skyrim game files.
- **Root Relative Containment:** The folder `SKYRECOM` is created **strictly inside the user-selected game folder** (`<GAME_ROOT>/SKYRECOM/`).
- **No Global Leakage:** The port never creates files in the phone storage root or hardcoded `/sdcard/Android/data/` directories without user configuration.
- **Read-Only Original Assets:** Original ESMs, BSAs, and resources in `<GAME_ROOT>/Data/` are opened strictly read-only. User saves, logs, and generated configs reside exclusively inside `<GAME_ROOT>/SKYRECOM/`.

---

## 2. Directory Hierarchy Mapping
```
<GAME_ROOT>/ (Selected by user on smartphone)
├── TESV.exe                          [Original game file, read-only]
├── SkyrimLauncher.exe                 [Original game file, read-only]
├── binkw32.dll                        [Original game file, read-only]
├── steam_api.dll                      [Original game file, read-only]
├── Skyrim_default.ini                 [Original default configuration]
├── Data/                              [Original game assets, strictly read-only]
│   ├── Skyrim.esm
│   ├── Update.esm
│   ├── Dawnguard.esm
│   ├── HearthFires.esm
│   ├── Dragonborn.esm
│   └── *.bsa / *.esp / Interface / Strings / Video
└── SKYRECOM/                          [Created idempotently inside GAME_ROOT]
    ├── Documents/
    │   └── Skyrim/
    │       ├── Skyrim.ini             [User config, initialized from defaults]
    │       ├── SkyrimPrefs.ini        [User preferences, initialized from defaults]
    │       ├── Saves/                 [Save games *.ess]
    │       └── Logs/
    │           └── Script/            [Papyrus script execution logs]
    ├── AppData/
    │   └── Local/
    │       └── Skyrim/
    │           ├── plugins.txt        [Active plugin list: Skyrim.esm, Update.esm, etc.]
    │           ├── DLCList.txt        [Active DLC list: Dawnguard, HearthFires, Dragonborn]
    │           └── loadorder.txt      [Optional, created only if specifically required]
    └── Recomp/
        ├── Cache/                     [AOT / shader cache]
        ├── Logs/                      [Port diagnostic logs]
        ├── Config/                    [Engine & platform overrides]
        └── dxvk.conf                  [Graphics config if integrated]
```

---

## 3. Windows API Virtual Path Resolution Matrix
| Windows Virtual Path / API Request | Underlying Windows Meaning | Android Virtual / Physical Target | Access Mode |
| :--- | :--- | :--- | :--- |
| `CSIDL_PERSONAL` / `FOLDERID_Documents` (`SHGetFolderPathA(..., CSIDL_PERSONAL, ...)`) | `%USERPROFILE%\Documents` | `<GAME_ROOT>/SKYRECOM/Documents/` | Read / Write |
| `Documents\My Games\Skyrim` | Skyrim user documents directory | `<GAME_ROOT>/SKYRECOM/Documents/Skyrim/` *(Note: `My Games` omitted by design)* | Read / Write |
| `Documents\My Games\Skyrim\Saves` | Saved game states (`*.ess`) | `<GAME_ROOT>/SKYRECOM/Documents/Skyrim/Saves/` | Read / Write |
| `Documents\My Games\Skyrim\Logs\Script` | Papyrus engine script logs | `<GAME_ROOT>/SKYRECOM/Documents/Skyrim/Logs/Script/` | Read / Write |
| `CSIDL_LOCAL_APPDATA` (`SHGetFolderPathA(..., CSIDL_LOCAL_APPDATA, ...)`) | `%LOCALAPPDATA%` (`AppData\Local`) | `<GAME_ROOT>/SKYRECOM/AppData/Local/` | Read / Write |
| `%LOCALAPPDATA%\Skyrim` | Plugin and load order data | `<GAME_ROOT>/SKYRECOM/AppData/Local/Skyrim/` | Read / Write |
| `%LOCALAPPDATA%\Skyrim\plugins.txt` | Active plugins list | `<GAME_ROOT>/SKYRECOM/AppData/Local/Skyrim/plugins.txt` | Read / Write |
| `%LOCALAPPDATA%\Skyrim\DLCList.txt` | DLC load list | `<GAME_ROOT>/SKYRECOM/AppData/Local/Skyrim/DLCList.txt` | Read / Write |
| Installation Root (`GetModuleFileNameA(NULL, ...)`, CWD) | Working directory | `<GAME_ROOT>/` | Read-Only for assets |

---

## 4. Idempotency & User Preservation Rules
1. Never overwrite existing `Skyrim.ini`, `SkyrimPrefs.ini`, or save files (`*.ess`).
2. If `Skyrim.ini` does not exist in `SKYRECOM/Documents/Skyrim/`, generate it using verified defaults from `Skyrim_default.ini`.
3. If `plugins.txt` does not exist in `SKYRECOM/AppData/Local/Skyrim/`, generate it by inspecting the ESM/ESP files physically present in `Data/`.
4. Ensure path normalization handles case-insensitivity, forward/backward slashes (`\` and `/`), and long paths gracefully.
