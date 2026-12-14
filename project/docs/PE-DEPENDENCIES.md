# SKYRECOM LE — PE DEPENDENCIES & ASSET MATRIX
**Revision:** 1.0  
**Target Executable:** `TESV.exe.unpacked.exe`  
**Date:** 2026-11-23  

---

## 1. Physical Assets in Installation Directory (`GAME_DIR`)
### Core Game Files:
- `D3DX9_42.dll` (1,892,184 bytes)
- `SkyrimLauncher.exe` (1,907,024 bytes)
- `Skyrim_default.ini` (1,056 bytes)
- `TESV.exe` (18,024,240 bytes)
- `TESV.exe.unpacked.exe` (17,462,064 bytes)
- `VeryHigh.ini` (1,181 bytes)
- `X3DAudio1_7.dll` (22,360 bytes)
- `atimgpud.dll` (165,304 bytes)
- `binkw32.dll` (214,016 bytes)
- `high.ini` (1,159 bytes)
- `low.ini` (1,132 bytes)
- `medium.ini` (1,150 bytes)
- `readme.txt` (3,877 bytes)
- `steam_api.dll` (120,616 bytes)
- `unins000.dat` (27,230 bytes)
- `unins000.exe` (717,985 bytes)

### Data Folder Assets (`GAME_DIR/Data`):
- `Dawnguard.bsa` (1,187,540,597 bytes)
- `Dawnguard.esm` (25,056,932 bytes)
- `Dragonborn.bsa` (1,803,105,365 bytes)
- `Dragonborn.esm` (64,510,413 bytes)
- `HearthFires.bsa` (140,252,452 bytes)
- `HearthFires.esm` (3,565,491 bytes)
- `HighResTexturePack01.bsa` (1,640,626,582 bytes)
- `HighResTexturePack01.esp` (66 bytes)
- `HighResTexturePack02.bsa` (1,875,868,906 bytes)
- `HighResTexturePack02.esp` (66 bytes)
- `HighResTexturePack03.bsa` (1,201,576,510 bytes)
- `HighResTexturePack03.esp` (66 bytes)
- `[Interface/]` (directory)
- `Skyrim - Animations.bsa` (42,365,780 bytes)
- `Skyrim - Interface.bsa` (34,708,888 bytes)
- `Skyrim - Meshes.bsa` (1,520,899,887 bytes)
- `Skyrim - Misc.bsa` (177,490,631 bytes)
- `Skyrim - Shaders.bsa` (25,690,987 bytes)
- `Skyrim - Sounds.bsa` (953,785,521 bytes)
- `Skyrim - Textures.bsa` (1,388,866,502 bytes)
- `Skyrim - Voices.bsa` (1,458,554,685 bytes)
- `Skyrim - VoicesExtra.bsa` (13,016,190 bytes)
- `Skyrim.esm` (249,371,467 bytes)
- `[Strings/]` (directory)
- `Update.bsa` (17,428,297 bytes)
- `Update.esm` (1,518,686 bytes)
- `[Video/]` (directory)

---

## 2. Imported Dynamic Link Libraries (IAT)
| DLL Name | Function Count | Location Status | Role in Skyrim LE |
| :--- | :--- | :--- | :--- |
| `advapi32.dll` | 6 | System / OS DLL | Shell / Registry |
| `binkw32.dll` | 9 | Present in GAME_DIR | Bink Video Player |
| `d3d9.dll` | 1 | System / OS DLL | Direct3D 9 Graphics |
| `d3dx9_42.dll` | 18 | Present in GAME_DIR | Direct3D 9 Graphics |
| `dinput8.dll` | 1 | System / OS DLL | Game Controller / Input |
| `gdi32.dll` | 4 | System / OS DLL | Windowing & UI |
| `kernel32.dll` | 153 | System / OS DLL | Base Win32 OS Runtime |
| `ole32.dll` | 6 | System / OS DLL | COM Runtime |
| `shell32.dll` | 2 | System / OS DLL | Shell / Registry |
| `steam_api.dll` | 5 | Present in GAME_DIR | Steam DRM/Stats API |
| `user32.dll` | 34 | System / OS DLL | Windowing & UI |
| `winmm.dll` | 1 | System / OS DLL | Audio & Multimedia |
| `wsock32.dll` | 21 | System / OS DLL | WinSock Networking |
| `x3daudio1_7.dll` | 2 | Present in GAME_DIR | Audio & Multimedia |
| `xinput1_3.dll` | 3 | System / OS DLL | Game Controller / Input |

---

## 3. Imported Functions by Subsystem

### `advapi32.dll` (6 imports):
- `GetUserNameA`
- `RegCloseKey`
- `RegCreateKeyExA`
- `RegOpenKeyExA`
- `RegQueryValueExA`
- `RegSetValueExA`

### `binkw32.dll` (9 imports):
- `_BinkClose@4`
- `_BinkCopyToBufferRect@44`
- `_BinkDoFrame@4`
- `_BinkNextFrame@4`
- `_BinkOpen@8`
- `_BinkOpenDirectSound@4`
- `_BinkPause@8`
- `_BinkSetSoundSystem@8`
- `_BinkWait@4`

### `d3d9.dll` (1 imports):
- `D3DPERF_SetOptions`

### `d3dx9_42.dll` (18 imports):
- `D3DXCompileShader`
- `D3DXCreateCubeTextureFromFileInMemory`
- `D3DXCreateTextureFromFileExA`
- `D3DXCreateTextureFromFileInMemory`
- `D3DXCreateVolumeTextureFromFileInMemory`
- `D3DXGetImageInfoFromFileA`
- `D3DXGetImageInfoFromFileInMemory`
- `D3DXLoadSurfaceFromMemory`
- `D3DXLoadSurfaceFromSurface`
- `D3DXMatrixInverse`
- `D3DXMatrixMultiply`
- `D3DXMatrixMultiplyTranspose`
- `D3DXMatrixTranspose`
- `D3DXPlaneNormalize`
- `D3DXPlaneTransform`
- `D3DXVec3Normalize`
- `D3DXVec3TransformCoord`
- `D3DXVec3TransformNormal`

### `dinput8.dll` (1 imports):
- `DirectInput8Create`

### `gdi32.dll` (4 imports):
- `CreateDCA`
- `DeleteDC`
- `ExtEscape`
- `GetStockObject`

### `kernel32.dll` (153 imports):
- `CloseHandle`
- `CompareFileTime`
- `CompareStringA`
- `CompareStringW`
- `CopyFileA`
- `CreateDirectoryA`
- `CreateEventA`
- `CreateFileA`
- `CreateMutexA`
- `CreateSemaphoreA`
- `CreateThread`
- `DebugBreak`
- `DeleteCriticalSection`
- `DeleteFileA`
- `EnterCriticalSection`
- `EnumSystemLocalesA`
- `ExitProcess`
- `ExitThread`
- `FileTimeToLocalFileTime`
- `FileTimeToSystemTime`
- `FindClose`
- `FindFirstFileA`
- `FindNextFileA`
- `FlushFileBuffers`
- `FormatMessageA`
- `FreeEnvironmentStringsA`
- `FreeEnvironmentStringsW`
- `FreeLibrary`
- `GetACP`
- `GetCPInfo`
- `GetCommandLineA`
- `GetComputerNameA`
- `GetConsoleCP`
- `GetConsoleMode`
- `GetConsoleOutputCP`
- `GetCurrentDirectoryA`
- `GetCurrentProcess`
- `GetCurrentProcessId`
- `GetCurrentThread`
- `GetCurrentThreadId`
- `GetDateFormatA`
- `GetDiskFreeSpaceExA`
- `GetDriveTypeA`
- `GetEnvironmentStrings`
- `GetEnvironmentStringsW`
- `GetExitCodeThread`
- `GetFileAttributesA`
- `GetFileAttributesExA`
- `GetFileInformationByHandle`
- `GetFileSizeEx`
- `GetFileTime`
- `GetFileType`
- `GetFullPathNameA`
- `GetLastError`
- `GetLocalTime`
- `GetLocaleInfoA`
- `GetLocaleInfoW`
- `GetModuleFileNameA`
- `GetModuleHandleA`
- `GetModuleHandleW`
- `GetOEMCP`
- `GetPrivateProfileIntA`
- `GetPrivateProfileStringA`
- `GetProcAddress`
- `GetProcessHeap`
- `GetStartupInfoA`
- `GetStdHandle`
- `GetStringTypeA`
- `GetStringTypeW`
- `GetSystemInfo`
- `GetSystemTimeAsFileTime`
- `GetTickCount`
- `GetTimeFormatA`
- `GetTimeZoneInformation`
- `GetUserDefaultLCID`
- `GetVersionExA`
- `GlobalMemoryStatusEx`
- `HeapAlloc`
- `HeapCreate`
- `HeapFree`
- `HeapReAlloc`
- `HeapSize`
- `InitializeCriticalSection`
- `InitializeCriticalSectionAndSpinCount`
- `InterlockedCompareExchange`
- `InterlockedDecrement`
- `InterlockedExchange`
- `InterlockedExchangeAdd`
- `InterlockedIncrement`
- `IsBadWritePtr`
- `IsDebuggerPresent`
- `IsProcessorFeaturePresent`
- `IsValidCodePage`
- `IsValidLocale`
- `LCMapStringA`
- `LCMapStringW`
- `LeaveCriticalSection`
- `LoadLibraryA`
- `LocalFileTimeToFileTime`
- `LocalFree`
- `MoveFileA`
- `MultiByteToWideChar`
- `OpenEventA`
- `OpenMutexA`
- `OutputDebugStringA`
- `PeekNamedPipe`
- `QueryPerformanceCounter`
- `QueryPerformanceFrequency`
- `RaiseException`
- `ReadFile`
- `ReadFileEx`
- `ReleaseMutex`
- `ReleaseSemaphore`
- `ResetEvent`
- `ResumeThread`
- `RtlUnwind`
- `SetEndOfFile`
- `SetEnvironmentVariableA`
- `SetEvent`
- `SetFilePointer`
- `SetFilePointerEx`
- `SetFileTime`
- `SetHandleCount`
- `SetLastError`
- `SetStdHandle`
- `SetThreadAffinityMask`
- `SetThreadIdealProcessor`
- `SetThreadPriority`
- `SetUnhandledExceptionFilter`
- `Sleep`
- `SleepEx`
- `SuspendThread`
- `SystemTimeToFileTime`
- `SystemTimeToTzSpecificLocalTime`
- `TerminateProcess`
- `TlsAlloc`
- `TlsFree`
- `TlsGetValue`
- `TlsSetValue`
- `UnhandledExceptionFilter`
- `VirtualAlloc`
- `VirtualFree`
- `VirtualQuery`
- `WaitForMultipleObjects`
- `WaitForSingleObject`
- `WideCharToMultiByte`
- `WriteConsoleA`
- `WriteConsoleW`
- `WriteFile`
- `WriteFileEx`
- `WritePrivateProfileStringA`
- `lstrcatA`
- `lstrcpyA`

### `ole32.dll` (6 imports):
- `CoCreateInstance`
- `CoInitialize`
- `CoInitializeEx`
- `CoTaskMemAlloc`
- `CoTaskMemFree`
- `CoUninitialize`

### `shell32.dll` (2 imports):
- `SHGetFolderPathA`
- `ShellExecuteA`

### `steam_api.dll` (5 imports):
- `SteamAPI_Init`
- `SteamAPI_RegisterCallback`
- `SteamAPI_RunCallbacks`
- `SteamAPI_UnregisterCallback`
- `SteamUserStats`

### `user32.dll` (34 imports):
- `AdjustWindowRect`
- `CallNextHookEx`
- `CreateWindowExA`
- `DefWindowProcA`
- `DispatchMessageA`
- `EnumChildWindows`
- `FindWindowA`
- `GetActiveWindow`
- `GetAsyncKeyState`
- `GetClassLongA`
- `GetClassNameA`
- `GetClientRect`
- `GetCursorPos`
- `GetDlgItem`
- `GetForegroundWindow`
- `GetKeyState`
- `GetKeyboardLayout`
- `GetSystemMetrics`
- `GetWindowInfo`
- `GetWindowLongA`
- `GetWindowTextA`
- `LoadIconA`
- `MapVirtualKeyA`
- `MessageBoxA`
- `PeekMessageA`
- `RegisterClassA`
- `SetForegroundWindow`
- `SetWindowPos`
- `SetWindowTextA`
- `SetWindowsHookExA`
- `ShowCursor`
- `ToUnicode`
- `TranslateMessage`
- `UnhookWindowsHookEx`

### `winmm.dll` (1 imports):
- `timeGetTime`

### `wsock32.dll` (21 imports):
- `WSAAsyncSelect`
- `WSAGetLastError`
- `WSAStartup`
- `__WSAFDIsSet`
- `accept`
- `bind`
- `closesocket`
- `connect`
- `gethostbyname`
- `gethostname`
- `htons`
- `inet_addr`
- `inet_ntoa`
- `ioctlsocket`
- `listen`
- `ntohs`
- `recv`
- `select`
- `send`
- `setsockopt`
- `socket`

### `x3daudio1_7.dll` (2 imports):
- `X3DAudioCalculate`
- `X3DAudioInitialize`

### `xinput1_3.dll` (3 imports):
- `Ordinal_2`
- `Ordinal_3`
- `Ordinal_4`