#ifndef SKYRECOM_VFS_H
#define SKYRECOM_VFS_H

#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GENERIC_READ    0x80000000
#define GENERIC_WRITE   0x40000000
#define GENERIC_EXECUTE 0x20000000
#define GENERIC_ALL     0x10000000

#define FILE_SHARE_READ   0x00000001
#define FILE_SHARE_WRITE  0x00000002
#define FILE_SHARE_DELETE 0x00000004

#define CREATE_NEW        1
#define CREATE_ALWAYS     2
#define OPEN_EXISTING     3
#define OPEN_ALWAYS       4
#define TRUNCATE_EXISTING 5

#define FILE_BEGIN   0
#define FILE_CURRENT 1
#define FILE_END     2

#define FILE_ATTRIBUTE_READONLY  0x00000001
#define FILE_ATTRIBUTE_HIDDEN    0x00000002
#define FILE_ATTRIBUTE_DIRECTORY 0x00000010
#define FILE_ATTRIBUTE_ARCHIVE   0x00000020
#define FILE_ATTRIBUTE_NORMAL    0x00000080
#define INVALID_FILE_ATTRIBUTES  ((DWORD)-1)
#define INVALID_FILE_SIZE        ((DWORD)0xFFFFFFFF)

/* Exact 32-bit x86 Win32 WIN32_FIND_DATAA (320 bytes) */
typedef struct {
    uint32_t dwFileAttributes;
    uint32_t ftCreationTimeLow;
    uint32_t ftCreationTimeHigh;
    uint32_t ftLastAccessTimeLow;
    uint32_t ftLastAccessTimeHigh;
    uint32_t ftLastWriteTimeLow;
    uint32_t ftLastWriteTimeHigh;
    uint32_t nFileSizeHigh;
    uint32_t nFileSizeLow;
    uint32_t dwReserved0;
    uint32_t dwReserved1;
    char     cFileName[260];
    char     cAlternateFileName[14];
    uint16_t _pad;
} SKYRECOM_WIN32_FIND_DATAA;

/* Exact 32-bit x86 Win32 WIN32_FILE_ATTRIBUTE_DATA (36 bytes) */
typedef struct {
    uint32_t dwFileAttributes;
    uint32_t ftCreationTimeLow;
    uint32_t ftCreationTimeHigh;
    uint32_t ftLastAccessTimeLow;
    uint32_t ftLastAccessTimeHigh;
    uint32_t ftLastWriteTimeLow;
    uint32_t ftLastWriteTimeHigh;
    uint32_t nFileSizeHigh;
    uint32_t nFileSizeLow;
} SKYRECOM_FILE_ATTR_DATA;

/* Initialization of Virtual File System with Game Root & Managed User Data Root */
int  skyrecom_vfs_init(const char* game_root_path);
void skyrecom_vfs_set_user_root(const char* user_root_path);
const char* skyrecom_vfs_get_game_root(void);
const char* skyrecom_vfs_get_user_root(void);
void skyrecom_vfs_cleanup(void);

/* Path Normalization: converts Windows backslashes, drive letters, and resolves case */
int  skyrecom_vfs_resolve_path(const char* win_path, char* out_native_path, size_t max_len);

/* Win32 File APIs */
HANDLE skyrecom_create_file_a(const char* lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                              void* lpSecurityAttributes, DWORD dwCreationDisposition,
                              DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
BOOL   skyrecom_read_file(HANDLE hFile, LPVOID lpBuffer, DWORD nNumberOfBytesToRead,
                          DWORD* lpNumberOfBytesRead, void* lpOverlapped);
BOOL   skyrecom_write_file(HANDLE hFile, LPCVOID lpBuffer, DWORD nNumberOfBytesToWrite,
                           DWORD* lpNumberOfBytesWritten, void* lpOverlapped);
BOOL   skyrecom_read_file_at(HANDLE hFile, uint64_t offset, LPVOID lpBuffer, DWORD nNumberOfBytesToRead,
                             DWORD* lpNumberOfBytesRead);
BOOL   skyrecom_write_file_at(HANDLE hFile, uint64_t offset, LPCVOID lpBuffer, DWORD nNumberOfBytesToWrite,
                              DWORD* lpNumberOfBytesWritten);
DWORD  skyrecom_set_file_pointer(HANDLE hFile, LONG lDistanceToMove, LONG* lpDistanceToMoveHigh, DWORD dwMoveMethod);
DWORD  skyrecom_get_file_size(HANDLE hFile, DWORD* lpFileSizeHigh);
BOOL   skyrecom_get_file_size_ex(HANDLE hFile, int64_t* lpFileSize);
BOOL   skyrecom_get_file_time(HANDLE hFile, uint64_t* lpCreation, uint64_t* lpLastAccess, uint64_t* lpLastWrite);
BOOL   skyrecom_flush_file_buffers(HANDLE hFile);
BOOL   skyrecom_set_end_of_file(HANDLE hFile);
BOOL   skyrecom_close_handle(HANDLE hObject);
DWORD  skyrecom_get_file_attributes_a(const char* lpFileName);
BOOL   skyrecom_get_file_attributes_ex_a(const char* lpFileName, SKYRECOM_FILE_ATTR_DATA* out_data);
BOOL   skyrecom_create_directory_a(const char* lpPathName);
BOOL   skyrecom_delete_file_a(const char* lpFileName);
BOOL   skyrecom_copy_file_a(const char* lpExisting, const char* lpNew, BOOL bFailIfExists);
BOOL   skyrecom_move_file_a(const char* lpExisting, const char* lpNew);

/* Win32 Directory Enumeration (0x21xxxxxx inside 0x20000000 VFS domain) */
HANDLE skyrecom_find_first_file_a(const char* lpFileName, SKYRECOM_WIN32_FIND_DATAA* out_data);
BOOL   skyrecom_find_next_file_a(HANDLE hFind, SKYRECOM_WIN32_FIND_DATAA* out_data);
BOOL   skyrecom_find_close(HANDLE hFind);

/* Lightweight atomic I/O counters for Live Monitor / P1 diagnostics */
void   skyrecom_vfs_get_io_stats(uint64_t* out_read_calls, uint64_t* out_read_bytes);

/* One-shot save load (in-memory Skyrim.ini + native Skyrim LE BGSSaveLoadManager trigger) */
void   skyrecom_vfs_set_oneshot_load_save(const char* save_name);
int    skyrecom_vfs_has_oneshot_load(void);
int    skyrecom_vfs_poll_oneshot_load(char* out_save, size_t cap, uint32_t delay_frames);
void   skyrecom_vfs_clear_oneshot_load(void);
/* Direct Load UI overlay stage: 0=idle, 1=booting, 2=load_triggered, 3=loading_menu_open, 4=done */
void   skyrecom_vfs_set_direct_load_stage(int stage);
int    skyrecom_vfs_get_direct_load_stage(void);
void   skyrecom_vfs_set_oneshot_load_force(int force);
void   skyrecom_vfs_set_ps_gamepad_override(int enabled);
void   skyrecom_vfs_set_button_icon_theme(int theme); /* 0=xbox, 1=playstation, 2=nintendo */
void   skyrecom_vfs_set_large_fonts(int enabled);
void   skyrecom_vfs_set_exe_path(const char* native_exe_path);
void   skyrecom_vfs_set_dds_max_dim(uint32_t max_dim);
uint32_t skyrecom_vfs_get_dds_max_dim(void);
int    skyrecom_vfs_get_oneshot_load_force(void);

/* Win32 PrivateProfile (INI) APIs */
DWORD skyrecom_profile_read_native(const char* section, const char* key, const char* fallback,
                                   char* out, DWORD capacity, const char* native_path);
BOOL skyrecom_profile_write_native(const char* section, const char* key, const char* value, const char* native_path);
DWORD  skyrecom_get_private_profile_string_a(const char* lpAppName, const char* lpKeyName, const char* lpDefault,
                                             char* lpReturnedString, DWORD nSize, const char* lpFileName);
DWORD  skyrecom_get_private_profile_section_a(const char* lpAppName, char* lpReturnedString,
                                              DWORD nSize, const char* lpFileName);
DWORD  skyrecom_get_private_profile_section_names_a(char* lpszReturnBuffer, DWORD nSize, const char* lpFileName);
UINT   skyrecom_get_private_profile_int_a(const char* lpAppName, const char* lpKeyName, INT nDefault, const char* lpFileName);
BOOL   skyrecom_write_private_profile_string_a(const char* lpAppName, const char* lpKeyName,
                                               const char* lpString, const char* lpFileName);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_VFS_H */
