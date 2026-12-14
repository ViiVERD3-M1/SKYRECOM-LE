# SKYRECOM LE — CATÁLOGO E CLASSIFICAÇÃO DAS IMPORTAÇÕES WIN32 (PE)

**Total de DLLs:** 15  
**Total de Funções Importadas:** 266  

## 1. Resumo por DLL

| DLL | Quantidade de APIs | Domínio Funcional Predominante | Prioridade na Fundação |
| :--- | :--- | :--- | :--- |
| `KERNEL32.DLL` | **153** | FILE_IO | HIGH |
| `USER32.DLL` | **34** | WINDOW_INPUT | MEDIUM |
| `WSOCK32.DLL` | **21** | NETWORK | LOW |
| `D3DX9_42.DLL` | **18** | GRAPHICS | HIGH |
| `BINKW32.DLL` | **9** | VIDEO_BINK | MEDIUM |
| `ADVAPI32.DLL` | **6** | MISC_SYSTEM | MEDIUM |
| `OLE32.DLL` | **6** | MISC_SYSTEM | MEDIUM |
| `STEAM_API.DLL` | **5** | MISC_SYSTEM | MEDIUM |
| `GDI32.DLL` | **4** | MISC_SYSTEM | MEDIUM |
| `XINPUT1_3.DLL` | **3** | MISC_SYSTEM | MEDIUM |
| `SHELL32.DLL` | **2** | MISC_SYSTEM | MEDIUM |
| `X3DAUDIO1_7.DLL` | **2** | AUDIO | HIGH |
| `DINPUT8.DLL` | **1** | MISC_SYSTEM | MEDIUM |
| `WINMM.DLL` | **1** | MISC_SYSTEM | MEDIUM |
| `D3D9.DLL` | **1** | GRAPHICS | HIGH |

## 2. Detalhamento das Importações por DLL

### ADVAPI32.DLL (6 APIs)

| Função | Endereço IAT | Domínio | Prioridade | Estado |
| :--- | :--- | :--- | :--- | :--- |
| `RegCloseKey` | `0x106b000` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `RegSetValueExA` | `0x106b004` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `RegQueryValueExA` | `0x106b008` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `RegOpenKeyExA` | `0x106b00c` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `RegCreateKeyExA` | `0x106b010` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetUserNameA` | `0x106b014` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |

### BINKW32.DLL (9 APIs)

| Função | Endereço IAT | Domínio | Prioridade | Estado |
| :--- | :--- | :--- | :--- | :--- |
| `_BinkOpen@8` | `0x106b3b4` | `VIDEO_BINK` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `_BinkOpenDirectSound@4` | `0x106b3b8` | `VIDEO_BINK` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `_BinkNextFrame@4` | `0x106b3bc` | `VIDEO_BINK` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `_BinkWait@4` | `0x106b3c0` | `VIDEO_BINK` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `_BinkPause@8` | `0x106b3c4` | `VIDEO_BINK` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `_BinkSetSoundSystem@8` | `0x106b3c8` | `VIDEO_BINK` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `_BinkDoFrame@4` | `0x106b3cc` | `VIDEO_BINK` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `_BinkCopyToBufferRect@44` | `0x106b3d0` | `VIDEO_BINK` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `_BinkClose@4` | `0x106b3d4` | `VIDEO_BINK` | `MEDIUM` | `NOT_IMPLEMENTED` |

### D3D9.DLL (1 APIs)

| Função | Endereço IAT | Domínio | Prioridade | Estado |
| :--- | :--- | :--- | :--- | :--- |
| `D3DPERF_SetOptions` | `0x106b3dc` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |

### D3DX9_42.DLL (18 APIs)

| Função | Endereço IAT | Domínio | Prioridade | Estado |
| :--- | :--- | :--- | :--- | :--- |
| `D3DXGetImageInfoFromFileInMemory` | `0x106b3e4` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXCreateTextureFromFileInMemory` | `0x106b3e8` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXCreateCubeTextureFromFileInMemory` | `0x106b3ec` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXCreateVolumeTextureFromFileInMemory` | `0x106b3f0` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXCompileShader` | `0x106b3f4` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXGetImageInfoFromFileA` | `0x106b3f8` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXCreateTextureFromFileExA` | `0x106b3fc` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXVec3TransformCoord` | `0x106b400` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXVec3TransformNormal` | `0x106b404` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXVec3Normalize` | `0x106b408` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXMatrixMultiplyTranspose` | `0x106b40c` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXLoadSurfaceFromSurface` | `0x106b410` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXMatrixInverse` | `0x106b414` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXMatrixTranspose` | `0x106b418` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXPlaneNormalize` | `0x106b41c` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXPlaneTransform` | `0x106b420` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXMatrixMultiply` | `0x106b424` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |
| `D3DXLoadSurfaceFromMemory` | `0x106b428` | `GRAPHICS` | `HIGH` | `NOT_IMPLEMENTED` |

### DINPUT8.DLL (1 APIs)

| Função | Endereço IAT | Domínio | Prioridade | Estado |
| :--- | :--- | :--- | :--- | :--- |
| `DirectInput8Create` | `0x106b01c` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |

### GDI32.DLL (4 APIs)

| Função | Endereço IAT | Domínio | Prioridade | Estado |
| :--- | :--- | :--- | :--- | :--- |
| `DeleteDC` | `0x106b024` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `ExtEscape` | `0x106b028` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetStockObject` | `0x106b02c` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `CreateDCA` | `0x106b030` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |

### KERNEL32.DLL (153 APIs)

| Função | Endereço IAT | Domínio | Prioridade | Estado |
| :--- | :--- | :--- | :--- | :--- |
| `CompareFileTime` | `0x106b038` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `FindFirstFileA` | `0x106b03c` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `lstrcpyA` | `0x106b040` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `lstrcatA` | `0x106b044` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `FileTimeToSystemTime` | `0x106b048` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `FileTimeToLocalFileTime` | `0x106b04c` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `LocalFree` | `0x106b050` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `FormatMessageA` | `0x106b054` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetLastError` | `0x106b058` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `CreateDirectoryA` | `0x106b05c` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `CreateSemaphoreA` | `0x106b060` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `CloseHandle` | `0x106b064` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `InitializeCriticalSection` | `0x106b068` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `DeleteCriticalSection` | `0x106b06c` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `EnterCriticalSection` | `0x106b070` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `LeaveCriticalSection` | `0x106b074` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `QueryPerformanceCounter` | `0x106b078` | `TIME` | `HIGH` | `NOT_IMPLEMENTED` |
| `QueryPerformanceFrequency` | `0x106b07c` | `TIME` | `HIGH` | `NOT_IMPLEMENTED` |
| `GetCurrentDirectoryA` | `0x106b080` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `DebugBreak` | `0x106b084` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `LocalFileTimeToFileTime` | `0x106b088` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `SystemTimeToFileTime` | `0x106b08c` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `GetLocalTime` | `0x106b090` | `TIME` | `HIGH` | `NOT_IMPLEMENTED` |
| `DeleteFileA` | `0x106b094` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `GetDriveTypeA` | `0x106b098` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `ExitProcess` | `0x106b09c` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `CopyFileA` | `0x106b0a0` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `SetUnhandledExceptionFilter` | `0x106b0a4` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `InterlockedExchange` | `0x106b0a8` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `InterlockedExchangeAdd` | `0x106b0ac` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetProcAddress` | `0x106b0b0` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `LoadLibraryA` | `0x106b0b4` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `FreeLibrary` | `0x106b0b8` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetTimeZoneInformation` | `0x106b0bc` | `TIME` | `HIGH` | `NOT_IMPLEMENTED` |
| `CreateMutexA` | `0x106b0c0` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `ResetEvent` | `0x106b0c4` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `FindNextFileA` | `0x106b0c8` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `GetSystemInfo` | `0x106b0cc` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `CreateEventA` | `0x106b0d0` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `ReleaseMutex` | `0x106b0d4` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `ResumeThread` | `0x106b0d8` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `SuspendThread` | `0x106b0dc` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `SetThreadPriority` | `0x106b0e0` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `SetThreadAffinityMask` | `0x106b0e4` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetCurrentThread` | `0x106b0e8` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `OutputDebugStringA` | `0x106b0ec` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `WriteConsoleW` | `0x106b0f0` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `GetConsoleOutputCP` | `0x106b0f4` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `WriteConsoleA` | `0x106b0f8` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `SetStdHandle` | `0x106b0fc` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `GetLocaleInfoW` | `0x106b100` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `IsValidLocale` | `0x106b104` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `EnumSystemLocalesA` | `0x106b108` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetUserDefaultLCID` | `0x106b10c` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `TlsSetValue` | `0x106b110` | `TLS` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetStringTypeA` | `0x106b114` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetLocaleInfoA` | `0x106b118` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `VirtualQuery` | `0x106b11c` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `PeekNamedPipe` | `0x106b120` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetFileInformationByHandle` | `0x106b124` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `FindClose` | `0x106b128` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `TlsFree` | `0x106b12c` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `TlsGetValue` | `0x106b130` | `TLS` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `TlsAlloc` | `0x106b134` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetConsoleMode` | `0x106b138` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetConsoleCP` | `0x106b13c` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `SetFilePointer` | `0x106b140` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `GetTickCount` | `0x106b144` | `TIME` | `HIGH` | `NOT_IMPLEMENTED` |
| `Sleep` | `0x106b148` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `InterlockedCompareExchange` | `0x106b14c` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `InterlockedIncrement` | `0x106b150` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `InterlockedDecrement` | `0x106b154` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `WaitForSingleObject` | `0x106b158` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `SetEvent` | `0x106b15c` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `ReleaseSemaphore` | `0x106b160` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `CompareStringW` | `0x106b164` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetCurrentProcessId` | `0x106b168` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetEnvironmentStringsW` | `0x106b16c` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `FreeEnvironmentStringsW` | `0x106b170` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetEnvironmentStrings` | `0x106b174` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `FreeEnvironmentStringsA` | `0x106b178` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetFileType` | `0x106b17c` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `SetHandleCount` | `0x106b180` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `HeapReAlloc` | `0x106b184` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `HeapCreate` | `0x106b188` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `IsValidCodePage` | `0x106b18c` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetOEMCP` | `0x106b190` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetACP` | `0x106b194` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `SetLastError` | `0x106b198` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetStdHandle` | `0x106b19c` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `GetCPInfo` | `0x106b1a0` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `LCMapStringW` | `0x106b1a4` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `LCMapStringA` | `0x106b1a8` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetVersionExA` | `0x106b1ac` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `IsProcessorFeaturePresent` | `0x106b1b0` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `IsBadWritePtr` | `0x106b1b4` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `GetDateFormatA` | `0x106b1b8` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetTimeFormatA` | `0x106b1bc` | `TIME` | `HIGH` | `NOT_IMPLEMENTED` |
| `RtlUnwind` | `0x106b1c0` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetModuleHandleW` | `0x106b1c4` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `HeapSize` | `0x106b1c8` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `HeapAlloc` | `0x106b1cc` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetStartupInfoA` | `0x106b1d0` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetProcessHeap` | `0x106b1d4` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetSystemTimeAsFileTime` | `0x106b1d8` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `HeapFree` | `0x106b1dc` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `IsDebuggerPresent` | `0x106b1e0` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `UnhandledExceptionFilter` | `0x106b1e4` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `TerminateProcess` | `0x106b1e8` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `MultiByteToWideChar` | `0x106b1ec` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `WideCharToMultiByte` | `0x106b1f0` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `SetThreadIdealProcessor` | `0x106b1f4` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetExitCodeThread` | `0x106b1f8` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetCurrentProcess` | `0x106b1fc` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetFullPathNameA` | `0x106b200` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `InitializeCriticalSectionAndSpinCount` | `0x106b204` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetStringTypeW` | `0x106b208` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetCurrentThreadId` | `0x106b20c` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetComputerNameA` | `0x106b210` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetCommandLineA` | `0x106b214` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetModuleHandleA` | `0x106b218` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `RaiseException` | `0x106b21c` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetFileAttributesA` | `0x106b220` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `GetPrivateProfileIntA` | `0x106b224` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `WritePrivateProfileStringA` | `0x106b228` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `GetPrivateProfileStringA` | `0x106b22c` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `WaitForMultipleObjects` | `0x106b230` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `SleepEx` | `0x106b234` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `SetFileTime` | `0x106b238` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `WriteFileEx` | `0x106b23c` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `SetEnvironmentVariableA` | `0x106b240` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `CompareStringA` | `0x106b244` | `GENERAL_WIN32` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `ReadFileEx` | `0x106b248` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `CreateFileA` | `0x106b24c` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `MoveFileA` | `0x106b250` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `FlushFileBuffers` | `0x106b254` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `VirtualFree` | `0x106b258` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetModuleFileNameA` | `0x106b25c` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `OpenEventA` | `0x106b260` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `OpenMutexA` | `0x106b264` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `VirtualAlloc` | `0x106b268` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GetFileAttributesExA` | `0x106b26c` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `GetDiskFreeSpaceExA` | `0x106b270` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `GlobalMemoryStatusEx` | `0x106b274` | `MEMORY` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `ExitThread` | `0x106b278` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `CreateThread` | `0x106b27c` | `THREAD_SYNC` | `CRITICAL` | `NOT_IMPLEMENTED` |
| `SystemTimeToTzSpecificLocalTime` | `0x106b280` | `TIME` | `HIGH` | `NOT_IMPLEMENTED` |
| `ReadFile` | `0x106b284` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `WriteFile` | `0x106b288` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `SetFilePointerEx` | `0x106b28c` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `SetEndOfFile` | `0x106b290` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `GetFileSizeEx` | `0x106b294` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |
| `GetFileTime` | `0x106b298` | `FILE_IO` | `HIGH` | `NOT_IMPLEMENTED` |

### OLE32.DLL (6 APIs)

| Função | Endereço IAT | Domínio | Prioridade | Estado |
| :--- | :--- | :--- | :--- | :--- |
| `CoTaskMemAlloc` | `0x106b430` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `CoTaskMemFree` | `0x106b434` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `CoInitializeEx` | `0x106b438` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `CoCreateInstance` | `0x106b43c` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `CoUninitialize` | `0x106b440` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `CoInitialize` | `0x106b444` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |

### SHELL32.DLL (2 APIs)

| Função | Endereço IAT | Domínio | Prioridade | Estado |
| :--- | :--- | :--- | :--- | :--- |
| `ShellExecuteA` | `0x106b2a0` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `SHGetFolderPathA` | `0x106b2a4` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |

### STEAM_API.DLL (5 APIs)

| Função | Endereço IAT | Domínio | Prioridade | Estado |
| :--- | :--- | :--- | :--- | :--- |
| `SteamAPI_Init` | `0x106b44c` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `SteamAPI_RunCallbacks` | `0x106b450` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `SteamAPI_RegisterCallback` | `0x106b454` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `SteamUserStats` | `0x106b458` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `SteamAPI_UnregisterCallback` | `0x106b45c` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |

### USER32.DLL (34 APIs)

| Função | Endereço IAT | Domínio | Prioridade | Estado |
| :--- | :--- | :--- | :--- | :--- |
| `TranslateMessage` | `0x106b2ac` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `PeekMessageA` | `0x106b2b0` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `DispatchMessageA` | `0x106b2b4` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `DefWindowProcA` | `0x106b2b8` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetAsyncKeyState` | `0x106b2bc` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `MessageBoxA` | `0x106b2c0` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `CreateWindowExA` | `0x106b2c4` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `AdjustWindowRect` | `0x106b2c8` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `RegisterClassA` | `0x106b2cc` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `LoadIconA` | `0x106b2d0` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `SetForegroundWindow` | `0x106b2d4` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `SetWindowTextA` | `0x106b2d8` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetActiveWindow` | `0x106b2dc` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetForegroundWindow` | `0x106b2e0` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetClassLongA` | `0x106b2e4` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetKeyboardLayout` | `0x106b2e8` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetSystemMetrics` | `0x106b2ec` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `FindWindowA` | `0x106b2f0` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetWindowLongA` | `0x106b2f4` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `SetWindowPos` | `0x106b2f8` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `SetWindowsHookExA` | `0x106b2fc` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `CallNextHookEx` | `0x106b300` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetDlgItem` | `0x106b304` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `EnumChildWindows` | `0x106b308` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetClassNameA` | `0x106b30c` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetWindowTextA` | `0x106b310` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `UnhookWindowsHookEx` | `0x106b314` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetClientRect` | `0x106b318` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `MapVirtualKeyA` | `0x106b31c` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `ToUnicode` | `0x106b320` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetKeyState` | `0x106b324` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetCursorPos` | `0x106b328` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `GetWindowInfo` | `0x106b32c` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `ShowCursor` | `0x106b330` | `WINDOW_INPUT` | `MEDIUM` | `NOT_IMPLEMENTED` |

### WINMM.DLL (1 APIs)

| Função | Endereço IAT | Domínio | Prioridade | Estado |
| :--- | :--- | :--- | :--- | :--- |
| `timeGetTime` | `0x106b338` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |

### WSOCK32.DLL (21 APIs)

| Função | Endereço IAT | Domínio | Prioridade | Estado |
| :--- | :--- | :--- | :--- | :--- |
| `socket` | `0x106b340` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `WSAGetLastError` | `0x106b344` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `recv` | `0x106b348` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `send` | `0x106b34c` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `gethostbyname` | `0x106b350` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `inet_addr` | `0x106b354` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `htons` | `0x106b358` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `select` | `0x106b35c` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `ioctlsocket` | `0x106b360` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `WSAAsyncSelect` | `0x106b364` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `setsockopt` | `0x106b368` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `inet_ntoa` | `0x106b36c` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `ntohs` | `0x106b370` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `accept` | `0x106b374` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `__WSAFDIsSet` | `0x106b378` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `gethostname` | `0x106b37c` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `listen` | `0x106b380` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `bind` | `0x106b384` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `WSAStartup` | `0x106b388` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `closesocket` | `0x106b38c` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |
| `connect` | `0x106b390` | `NETWORK` | `LOW` | `NOT_IMPLEMENTED` |

### X3DAUDIO1_7.DLL (2 APIs)

| Função | Endereço IAT | Domínio | Prioridade | Estado |
| :--- | :--- | :--- | :--- | :--- |
| `X3DAudioCalculate` | `0x106b398` | `AUDIO` | `HIGH` | `NOT_IMPLEMENTED` |
| `X3DAudioInitialize` | `0x106b39c` | `AUDIO` | `HIGH` | `NOT_IMPLEMENTED` |

### XINPUT1_3.DLL (3 APIs)

| Função | Endereço IAT | Domínio | Prioridade | Estado |
| :--- | :--- | :--- | :--- | :--- |
| `Ordinal_4` | `0x106b3a4` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `Ordinal_2` | `0x106b3a8` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |
| `Ordinal_3` | `0x106b3ac` | `MISC_SYSTEM` | `MEDIUM` | `NOT_IMPLEMENTED` |

