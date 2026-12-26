#include "skyrecom/vfs.h"
#include "skyrecom/tls.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <sys/stat.h>

#ifndef S_ISDIR
#define S_ISDIR(mode) (((mode) & S_IFMT) == S_IFDIR)
#endif

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <direct.h>
#define PATH_SEP '\\'
#else
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <pthread.h>
#include <errno.h>
#include <time.h>
#define PATH_SEP '/'
#endif

typedef struct {
    int     in_use;
    int     fd;
    FILE*   fp;
    int64_t cached_size; /* >= 0 for read-only files to avoid repeated fstat() syscalls */
    char*   mem_buf;     /* Optional in-memory override buffer (one-shot Skyrim.ini injection) */
    size_t   mem_size;
    size_t   mem_pos;
    uint64_t mem_ct;
    uint64_t mem_at;
    uint64_t mem_wt;
    char     path[512];
    DWORD   access;
    DWORD   share;
    uint8_t write_dirty;
    uint8_t is_ini;
    uint8_t dds_virt;    /* 1 when virtual DDS top-mip skip is active (read-only loose .dds) */
    uint8_t dds_hdr[128];/* Patched 128-byte DDS header reflecting skipped top mips */
    int64_t dds_skip;    /* Bytes skipped right after byte 128 in backing file */
    int64_t dds_vpos;    /* Current virtual read position [0..dds_vsize] */
    int64_t dds_vsize;   /* Virtual file size = real_file_size - dds_skip */
} vfs_file_t;

#if !defined(_WIN32)
typedef struct {
    char     name[260];
    uint32_t attrs;
    uint64_t size;
    uint64_t ct;
    uint64_t at;
    uint64_t wt;
} vfs_find_snap_entry_t;
#endif

typedef struct {
    int  in_use;
    char dir_native[512];
    char pattern[260];
#if defined(_WIN32)
    HANDLE hFind;
    WIN32_FIND_DATAA first_data;
    int    has_first;
#else
    DIR*                   dirp;
    vfs_find_snap_entry_t* snap;
    size_t                 snap_count;
    size_t                 snap_pos;
#endif
} vfs_find_t;

#define MAX_VFS_FILES    512
#define MAX_VFS_FINDERS  64

static vfs_file_t s_files[MAX_VFS_FILES];
static vfs_find_t s_finders[MAX_VFS_FINDERS];
static char s_game_root[512] = {0};
static char s_user_root[512] = {0};
static char s_oneshot_load_save[260] = {0};        /* Consumed on Skyrim.ini read (compat) */
static char s_oneshot_native_load_save[260] = {0}; /* Consumed by native BGSSaveLoadManager::Load */
static volatile int s_oneshot_native_active = 0;
static volatile int s_oneshot_saves_enumerated = 0;
static volatile int s_direct_load_stage = 0;
static volatile int s_oneshot_load_force = 0;
static uint32_t s_oneshot_ready_frames = 0u;

#if defined(_WIN32)
static INIT_ONCE s_vfs_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION s_vfs_cs;
static BOOL CALLBACK init_vfs_cs(PINIT_ONCE o, PVOID p, PVOID* c) {
    (void)o; (void)p; (void)c;
    InitializeCriticalSection(&s_vfs_cs);
    return TRUE;
}
static inline void vfs_lock(void) {
    InitOnceExecuteOnce(&s_vfs_lock_once, init_vfs_cs, NULL, NULL);
    EnterCriticalSection(&s_vfs_cs);
}
static inline void vfs_unlock(void) { LeaveCriticalSection(&s_vfs_cs); }
#else
static pthread_mutex_t s_vfs_mutex = PTHREAD_MUTEX_INITIALIZER;
static inline void vfs_lock(void)   { pthread_mutex_lock(&s_vfs_mutex); }
static inline void vfs_unlock(void) { pthread_mutex_unlock(&s_vfs_mutex); }
#endif

static uint64_t s_vfs_read_calls = 0u;
static uint64_t s_vfs_read_bytes = 0u;
static uint32_t s_vfs_dds_max_dim = 0u; /* Mirrors skyrecom_graphics_set_max_texture_dim() */
static uint32_t s_vfs_dds_skip_logs = 0u;

/* Small Read-Only Loose-File RAM LRU Cache (<=256 KiB/file, 4 MiB cap):
 * Eliminates repeated Android /dev/fuse open()+fstat()+read()+close() IPC round-trips
 * for hot read-only assets (.xml, .nif, .hkx, .ini, .json, .pex, etc.).
 * Automatically invalidated on any write/delete/copy/move targeting the cached path. */
#define VFS_RO_CACHE_SLOTS     32
#define VFS_RO_CACHE_MAX_FILE  (256u * 1024u)
#define VFS_RO_CACHE_MAX_TOTAL (4u * 1024u * 1024u)

typedef struct {
    int      used;
    char     path[512];
    uint8_t* data;
    size_t   size;
    uint64_t lru_seq;
    uint64_t ct;
    uint64_t at;
    uint64_t wt;
} vfs_ro_cache_ent_t;

static vfs_ro_cache_ent_t s_ro_cache[VFS_RO_CACHE_SLOTS];
static size_t             s_ro_cache_bytes = 0u;
static uint64_t           s_ro_cache_seq   = 0u;

static void vfs_ro_cache_invalidate_all_locked(void) {
    for (int i = 0; i < VFS_RO_CACHE_SLOTS; ++i) {
        if (s_ro_cache[i].used) {
            free(s_ro_cache[i].data);
            s_ro_cache[i].data = NULL;
            s_ro_cache[i].size = 0u;
            s_ro_cache[i].used = 0;
        }
    }
    s_ro_cache_bytes = 0u;
}

static void vfs_ro_cache_invalidate_path_locked(const char* resolved) {
    if (!resolved || !resolved[0]) return;
    for (int i = 0; i < VFS_RO_CACHE_SLOTS; ++i) {
        if (s_ro_cache[i].used && strcmp(s_ro_cache[i].path, resolved) == 0) {
            if (s_ro_cache_bytes >= s_ro_cache[i].size) s_ro_cache_bytes -= s_ro_cache[i].size;
            else s_ro_cache_bytes = 0u;
            free(s_ro_cache[i].data);
            s_ro_cache[i].data = NULL;
            s_ro_cache[i].size = 0u;
            s_ro_cache[i].used = 0;
            break;
        }
    }
}

static int vfs_ro_cache_is_eligible_path(const char* resolved) {
    size_t rlen = strlen(resolved);
    if (rlen >= 4u) {
        const char* e4 = resolved + rlen - 4u;
        /* Never cache mutable save/log/temp files */
        if ((e4[0] == '.') && (
            ((e4[1] | 32) == 'e' && (e4[2] | 32) == 's' && (e4[3] | 32) == 's') ||
            ((e4[1] | 32) == 't' && (e4[2] | 32) == 'm' && (e4[3] | 32) == 'p') ||
            ((e4[1] | 32) == 'b' && (e4[2] | 32) == 'a' && (e4[3] | 32) == 'k') ||
            ((e4[1] | 32) == 'l' && (e4[2] | 32) == 'o' && (e4[3] | 32) == 'g'))) {
            return 0;
        }
    }
    if (rlen >= 5u) {
        const char* e5 = resolved + rlen - 5u;
        if (e5[0] == '.' && (e5[1] | 32) == 's' && (e5[2] | 32) == 'k' &&
            (e5[3] | 32) == 's' && (e5[4] | 32) == 'e') {
            return 0;
        }
    }
    return 1;
}

static void vfs_ro_cache_put_locked(const char* resolved, const uint8_t* buf, size_t sz,
                                    uint64_t ct, uint64_t at, uint64_t wt) {
    if (!resolved || !buf || sz == 0u || sz > VFS_RO_CACHE_MAX_FILE) return;
    vfs_ro_cache_invalidate_path_locked(resolved);
    while (s_ro_cache_bytes + sz > VFS_RO_CACHE_MAX_TOTAL) {
        int oldest = -1;
        uint64_t min_seq = UINT64_MAX;
        for (int i = 0; i < VFS_RO_CACHE_SLOTS; ++i) {
            if (s_ro_cache[i].used && s_ro_cache[i].lru_seq < min_seq) {
                min_seq = s_ro_cache[i].lru_seq;
                oldest = i;
            }
        }
        if (oldest < 0) break;
        if (s_ro_cache_bytes >= s_ro_cache[oldest].size) s_ro_cache_bytes -= s_ro_cache[oldest].size;
        else s_ro_cache_bytes = 0u;
        free(s_ro_cache[oldest].data);
        s_ro_cache[oldest].data = NULL;
        s_ro_cache[oldest].used = 0;
    }
    int slot = -1;
    uint64_t min_seq = UINT64_MAX;
    for (int i = 0; i < VFS_RO_CACHE_SLOTS; ++i) {
        if (!s_ro_cache[i].used) { slot = i; break; }
        if (s_ro_cache[i].lru_seq < min_seq) { min_seq = s_ro_cache[i].lru_seq; slot = i; }
    }
    if (slot < 0) return;
    if (s_ro_cache[slot].used) {
        if (s_ro_cache_bytes >= s_ro_cache[slot].size) s_ro_cache_bytes -= s_ro_cache[slot].size;
        else s_ro_cache_bytes = 0u;
        free(s_ro_cache[slot].data);
        s_ro_cache[slot].data = NULL;
        s_ro_cache[slot].used = 0;
    }
    uint8_t* copy = (uint8_t*)malloc(sz);
    if (!copy) return;
    memcpy(copy, buf, sz);
    s_ro_cache[slot].used = 1;
    strncpy(s_ro_cache[slot].path, resolved, sizeof(s_ro_cache[slot].path) - 1);
    s_ro_cache[slot].path[sizeof(s_ro_cache[slot].path) - 1] = '\0';
    s_ro_cache[slot].data = copy;
    s_ro_cache[slot].size = sz;
    s_ro_cache[slot].lru_seq = ++s_ro_cache_seq;
    s_ro_cache[slot].ct = ct;
    s_ro_cache[slot].at = at;
    s_ro_cache[slot].wt = wt;
    s_ro_cache_bytes += sz;
}

void skyrecom_vfs_set_dds_max_dim(uint32_t max_dim) {
    __atomic_store_n(&s_vfs_dds_max_dim, max_dim, __ATOMIC_RELEASE);
}

uint32_t skyrecom_vfs_get_dds_max_dim(void) {
    return __atomic_load_n(&s_vfs_dds_max_dim, __ATOMIC_ACQUIRE);
}

static inline uint32_t vfs_rd32_le(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void vfs_wr32_le(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static int vfs_try_prepare_dds_mipskip(int fd, FILE* fp, int64_t file_size, uint32_t max_dim,
                                       uint8_t out_hdr[128], int64_t* out_skip, int64_t* out_vsize,
                                       const char* dbg_path) {
    if (max_dim == 0u || file_size <= 262144 || fd < 0) return 0;
    uint8_t hdr[128];
#if defined(_WIN32)
    if (!fp) return 0;
    if (fread(hdr, 1, 128, fp) != 128u) { _fseeki64(fp, 0, SEEK_SET); return 0; }
    _fseeki64(fp, 0, SEEK_SET);
#else
    (void)fp;
    ssize_t got = pread(fd, hdr, 128u, 0);
    if (got != 128) return 0;
#endif
    /* Magic "DDS " + dwSize == 124 + ddspf.dwSize == 32 */
    if (vfs_rd32_le(hdr + 0) != 0x20534444u) return 0;
    if (vfs_rd32_le(hdr + 4) != 124u) return 0;
    if (vfs_rd32_le(hdr + 76) != 32u) return 0;

    uint32_t h = vfs_rd32_le(hdr + 12);
    uint32_t w = vfs_rd32_le(hdr + 16);
    uint32_t depth = vfs_rd32_le(hdr + 24);
    uint32_t mips = vfs_rd32_le(hdr + 28);
    uint32_t pf_flags = vfs_rd32_le(hdr + 80);
    uint32_t fourcc = vfs_rd32_le(hdr + 84);
    uint32_t rgb_bits = vfs_rd32_le(hdr + 88);
    uint32_t caps2 = vfs_rd32_le(hdr + 112);

    /* Strict 2D power-of-two mipmapped texture only (never touch cubemaps, volumes, DX10, or 1-mip DDS) */
    if (depth > 1u || (caps2 & 0x00200200u) != 0u) return 0;
    if (mips <= 1u || mips > 16u) return 0;
    if (w < 4u || w > 16384u || (w & (w - 1u)) != 0u) return 0;
    if (h < 4u || h > 16384u || (h & (h - 1u)) != 0u) return 0;
    if (w <= max_dim && h <= max_dim) return 0;

    uint32_t block_bytes = 0u;
    uint32_t bpp = 0u;
    if (pf_flags & 0x4u /* DDPF_FOURCC */) {
        if (fourcc == 0x31545844u /* DXT1 */ || fourcc == 0x31495441u /* ATI1 */) {
            block_bytes = 8u;
        } else if (fourcc == 0x33545844u /* DXT3 */ || fourcc == 0x35545844u /* DXT5 */ ||
                   fourcc == 0x32495441u /* ATI2 */) {
            block_bytes = 16u;
        } else {
            return 0; /* Skip DX10 or exotic FourCC */
        }
    } else if ((pf_flags & (0x40u | 0x20000u)) != 0u) {
        if (rgb_bits == 8u || rgb_bits == 16u || rgb_bits == 24u || rgb_bits == 32u) {
            bpp = rgb_bits >> 3;
        } else {
            return 0;
        }
    } else {
        return 0;
    }

    uint32_t orig_w = w, orig_h = h;
    uint32_t cw = w, ch = h, cmips = mips;
    uint64_t skip_bytes = 0u;
    uint64_t total_bytes = 0u;
    uint32_t new_w = w, new_h = h, new_mips = mips;
    uint64_t new_lvl0_bytes = 0u;
    int skipping = 1;

    for (uint32_t lv = 0u; lv < mips; ++lv) {
        uint64_t lv_bytes;
        if (block_bytes != 0u) {
            uint64_t bw = (cw + 3u) >> 2; if (bw == 0u) bw = 1u;
            uint64_t bh = (ch + 3u) >> 2; if (bh == 0u) bh = 1u;
            lv_bytes = bw * bh * (uint64_t)block_bytes;
        } else {
            lv_bytes = (uint64_t)cw * (uint64_t)ch * (uint64_t)bpp;
        }
        total_bytes += lv_bytes;
        if (skipping && (cw > max_dim || ch > max_dim) && cmips > 1u && cw > 4u && ch > 4u) {
            skip_bytes += lv_bytes;
            cmips--;
        } else {
            if (skipping) {
                skipping = 0;
                new_w = cw;
                new_h = ch;
                new_mips = cmips;
                new_lvl0_bytes = lv_bytes;
            }
        }
        if (cw > 1u) cw >>= 1;
        if (ch > 1u) ch >>= 1;
    }

    if (skipping || skip_bytes == 0u || new_lvl0_bytes == 0u) return 0;
    if (128u + total_bytes > (uint64_t)file_size) return 0;
    if (128u + skip_bytes >= (uint64_t)file_size) return 0;

    memcpy(out_hdr, hdr, 128u);
    vfs_wr32_le(out_hdr + 12, new_h);
    vfs_wr32_le(out_hdr + 16, new_w);
    vfs_wr32_le(out_hdr + 20, (block_bytes != 0u) ? (uint32_t)new_lvl0_bytes : (new_w * bpp));
    vfs_wr32_le(out_hdr + 28, new_mips);
    *out_skip = (int64_t)skip_bytes;
    *out_vsize = file_size - (int64_t)skip_bytes;

    if (__atomic_fetch_add(&s_vfs_dds_skip_logs, 1u, __ATOMIC_RELAXED) < 6u) {
        const char* base = dbg_path ? strrchr(dbg_path, '/') : NULL;
        fprintf(stderr, "[VFS:DDS_MIPSKIP] '%s' %ux%u -> %ux%u (mips %u->%u, saved %.1f KiB FUSE I/O)\n",
                base ? (base + 1) : (dbg_path ? dbg_path : "?"),
                orig_w, orig_h, new_w, new_h, mips, new_mips, (double)skip_bytes / 1024.0);
    }
    return 1;
}

static BOOL vfs_read_dds_virt(vfs_file_t* f, int64_t vpos, void* lpBuffer,
                              DWORD nNumberOfBytesToRead, DWORD* out_read) {
    if (out_read) *out_read = 0u;
    if (nNumberOfBytesToRead == 0u || vpos < 0 || vpos >= f->dds_vsize) return TRUE;
    int64_t avail = f->dds_vsize - vpos;
    size_t want = ((int64_t)nNumberOfBytesToRead < avail) ? (size_t)nNumberOfBytesToRead : (size_t)avail;
    uint8_t* dst = (uint8_t*)lpBuffer;
    size_t total = 0u;

    if (vpos < 128) {
        size_t h_avail = (size_t)(128 - vpos);
        size_t h_take = (want < h_avail) ? want : h_avail;
        memcpy(dst, f->dds_hdr + vpos, h_take);
        dst += h_take;
        vpos += (int64_t)h_take;
        total += h_take;
        want -= h_take;
    }

    if (want > 0u) {
        int64_t real_off = vpos + f->dds_skip;
#if defined(_WIN32)
        vfs_lock();
        int64_t saved = _ftelli64(f->fp);
        size_t got = 0u;
        if (_fseeki64(f->fp, real_off, SEEK_SET) == 0) {
            got = fread(dst, 1, want, f->fp);
        }
        if (saved >= 0) _fseeki64(f->fp, saved, SEEK_SET);
        vfs_unlock();
        total += got;
#else
        size_t rem = want;
        while (rem > 0u) {
            ssize_t r = pread(f->fd, dst, rem, (off_t)real_off);
            if (r < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (r == 0) break;
            dst += (size_t)r;
            real_off += (int64_t)r;
            total += (size_t)r;
            rem -= (size_t)r;
        }
#endif
    }

    __atomic_fetch_add(&s_vfs_read_calls, 1u, __ATOMIC_RELAXED);
    if (total > 0u) __atomic_fetch_add(&s_vfs_read_bytes, (uint64_t)total, __ATOMIC_RELAXED);
    if (out_read) *out_read = (DWORD)total;
    return TRUE;
}

#define MAX_INI_CACHE_FILES   6
#define MAX_INI_CACHE_ENTRIES 512

typedef struct {
    char sec[64];
    char key[64];
    char val[256];
} ini_kv_t;

typedef struct {
    int      used;
    char     path[512];
    int      exists;
    int64_t  size;
    int64_t  mtime_sec;
    uint64_t last_stat_ms;
    int      count;
    int      complete;
    ini_kv_t entries[MAX_INI_CACHE_ENTRIES];
} ini_cache_file_t;

static ini_cache_file_t s_ini_cache[MAX_INI_CACHE_FILES];
static int s_ini_cache_next = 0;

#define MAX_INI_PATH_CACHE 16
typedef struct {
    int  used;
    char key[512];
    char resolved[512];
} ini_path_cache_t;
static ini_path_cache_t s_ini_path_cache[MAX_INI_PATH_CACHE];
static int s_ini_path_cache_next = 0;

static uint64_t vfs_monotonic_ms(void) {
#if defined(_WIN32)
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
#endif
}

#if !defined(_WIN32)
static uint32_t s_dir_cache_gen = 1u;
static void vfs_dir_cache_invalidate_all(void);
static void vfs_dir_cache_invalidate_dir(const char* dir_path);
static void vfs_dir_cache_invalidate_parent(const char* file_path);
#else
static inline void vfs_dir_cache_invalidate_all(void) {}
static inline void vfs_dir_cache_invalidate_dir(const char* dir_path) { (void)dir_path; }
static inline void vfs_dir_cache_invalidate_parent(const char* file_path) { (void)file_path; }
#endif

static void ini_cache_invalidate_all_locked(void) {
    for (int i = 0; i < MAX_INI_CACHE_FILES; ++i) {
        s_ini_cache[i].used = 0;
    }
    for (int i = 0; i < MAX_INI_PATH_CACHE; ++i) {
        s_ini_path_cache[i].used = 0;
    }
}

static int ascii_strncasecmp(const char* a, const char* b, size_t n);
static int ascii_strcasecmp_local(const char* a, const char* b);

static int is_skyrim_ini_path(const char* p) {
    if (!p || !*p) return 0;
    size_t len = strlen(p);
    if (len < 10u) return 0;
    const char* tail = p + (len - 10u);
    if (ascii_strcasecmp_local(tail, "skyrim.ini") != 0) return 0;
    if (len == 10u) return 1;
    char prev = p[len - 11u];
    return (prev == '/' || prev == '\\') ? 1 : 0;
}

void skyrecom_vfs_set_oneshot_load_save(const char* save_name) {
    vfs_lock();
    if (save_name && *save_name) {
        snprintf(s_oneshot_load_save, sizeof(s_oneshot_load_save), "%s", save_name);
        snprintf(s_oneshot_native_load_save, sizeof(s_oneshot_native_load_save), "%s", save_name);
        s_oneshot_ready_frames = 0u;
        __atomic_store_n(&s_oneshot_saves_enumerated, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&s_oneshot_native_active, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&s_direct_load_stage, 1, __ATOMIC_RELEASE);
    } else {
        s_oneshot_load_save[0] = '\0';
        s_oneshot_native_load_save[0] = '\0';
        s_oneshot_ready_frames = 0u;
        __atomic_store_n(&s_oneshot_saves_enumerated, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&s_oneshot_native_active, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&s_direct_load_stage, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&s_oneshot_load_force, 0, __ATOMIC_RELEASE);
    }
    ini_cache_invalidate_all_locked();
    vfs_unlock();
}

void skyrecom_vfs_set_direct_load_stage(int stage) {
    __atomic_store_n(&s_direct_load_stage, stage, __ATOMIC_RELEASE);
}

int skyrecom_vfs_get_direct_load_stage(void) {
    return __atomic_load_n(&s_direct_load_stage, __ATOMIC_ACQUIRE);
}

void skyrecom_vfs_set_oneshot_load_force(int force) {
    __atomic_store_n(&s_oneshot_load_force, force ? 1 : 0, __ATOMIC_RELEASE);
}

int skyrecom_vfs_get_oneshot_load_force(void) {
    return __atomic_load_n(&s_oneshot_load_force, __ATOMIC_ACQUIRE);
}

int skyrecom_vfs_has_oneshot_load(void) {
    return __atomic_load_n(&s_oneshot_native_active, __ATOMIC_ACQUIRE);
}

int skyrecom_vfs_poll_oneshot_load(char* out_save, size_t cap, uint32_t delay_frames) {
    if (!__atomic_load_n(&s_oneshot_native_active, __ATOMIC_ACQUIRE)) return 0;
    vfs_lock();
    if (s_oneshot_native_load_save[0] == '\0') {
        __atomic_store_n(&s_oneshot_native_active, 0, __ATOMIC_RELEASE);
        vfs_unlock();
        return 0;
    }
    s_oneshot_ready_frames++;
    if (s_oneshot_ready_frames < delay_frames) {
        vfs_unlock();
        return 0;
    }
    if (out_save && cap > 0u) {
        snprintf(out_save, cap, "%s", s_oneshot_native_load_save);
    }
    vfs_unlock();
    return 1;
}

void skyrecom_vfs_clear_oneshot_load(void) {
    vfs_lock();
    s_oneshot_native_load_save[0] = '\0';
    s_oneshot_ready_frames = 0u;
    __atomic_store_n(&s_oneshot_saves_enumerated, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_oneshot_native_active, 0, __ATOMIC_RELEASE);
    vfs_unlock();
}

static char* build_oneshot_skyrim_ini_buffer(FILE* fp, const char* save_name, size_t* out_len) {
    if (!fp || !save_name || !*save_name || !out_len) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) return NULL;
    long sz = ftell(fp);
    if (sz < 0 || sz > 2 * 1024 * 1024) return NULL;
    rewind(fp);

    char* orig = (char*)malloc((size_t)sz + 1u);
    if (!orig) return NULL;
    size_t got = (sz > 0) ? fread(orig, 1, (size_t)sz, fp) : 0u;
    orig[got] = '\0';

    char cmd_line[384];
    snprintf(cmd_line, sizeof(cmd_line), "load \"%s\"", save_name);
    size_t out_cap = got + strlen(cmd_line) + 128u;
    char* out = (char*)malloc(out_cap);
    if (!out) { free(orig); return NULL; }

    size_t pos = 0;
    int in_general = 0;
    int injected = 0;
    char* cursor = orig;
    while (*cursor) {
        char* nl = strchr(cursor, '\n');
        size_t line_len = nl ? (size_t)(nl - cursor + 1) : strlen(cursor);
        char line_copy[1024];
        size_t copy_n = (line_len < sizeof(line_copy) - 1u) ? line_len : (sizeof(line_copy) - 1u);
        memcpy(line_copy, cursor, copy_n);
        line_copy[copy_n] = '\0';

        /* Trim for inspection */
        char trimmed[1024];
        memcpy(trimmed, line_copy, copy_n + 1u);
        char* ts = trimmed;
        while (*ts && isspace((unsigned char)*ts)) ts++;
        size_t tlen = strlen(ts);
        while (tlen > 0 && isspace((unsigned char)ts[tlen - 1])) ts[--tlen] = '\0';

        if (ts[0] == '[') {
            if (in_general && !injected) {
                int n = snprintf(out + pos, out_cap - pos, "sStartingConsoleCommand=%s\r\n", cmd_line);
                if (n > 0) pos += (size_t)n;
                injected = 1;
            }
            in_general = (ascii_strcasecmp_local(ts, "[General]") == 0);
            memcpy(out + pos, line_copy, copy_n);
            pos += copy_n;
        } else if (in_general && !injected && ascii_strncasecmp(ts, "sStartingConsoleCommand", 23) == 0) {
            char* eq = strchr(ts + 23, '=');
            if (eq) {
                char* val = eq + 1;
                while (*val && isspace((unsigned char)*val)) val++;
                int n;
                if (*val) {
                    n = snprintf(out + pos, out_cap - pos, "sStartingConsoleCommand=%s; %s\r\n", val, cmd_line);
                } else {
                    n = snprintf(out + pos, out_cap - pos, "sStartingConsoleCommand=%s\r\n", cmd_line);
                }
                if (n > 0) pos += (size_t)n;
                injected = 1;
            } else {
                memcpy(out + pos, line_copy, copy_n);
                pos += copy_n;
            }
        } else {
            memcpy(out + pos, line_copy, copy_n);
            pos += copy_n;
        }
        cursor += line_len;
    }

    if (!injected) {
        int n;
        if (in_general) {
            n = snprintf(out + pos, out_cap - pos, "\r\nsStartingConsoleCommand=%s\r\n", cmd_line);
        } else {
            n = snprintf(out + pos, out_cap - pos, "\r\n[General]\r\nsStartingConsoleCommand=%s\r\n", cmd_line);
        }
        if (n > 0) pos += (size_t)n;
    }

    free(orig);
    *out_len = pos;
    return out;
}

static void vfs_stat_sig(const char* path, int* out_exists, int64_t* out_size, int64_t* out_mtime) {
    if (!path || !*path) {
        *out_exists = 0; *out_size = 0; *out_mtime = 0;
        return;
    }
#if defined(_WIN32)
    struct _stat64 st;
    if (_stat64(path, &st) != 0) {
        *out_exists = 0; *out_size = 0; *out_mtime = 0;
        return;
    }
    *out_exists = 1;
    *out_size = (int64_t)st.st_size;
    *out_mtime = (int64_t)st.st_mtime;
#else
    struct stat st;
    if (stat(path, &st) != 0) {
        *out_exists = 0; *out_size = 0; *out_mtime = 0;
        return;
    }
    *out_exists = 1;
    *out_size = (int64_t)st.st_size;
    *out_mtime = (int64_t)st.st_mtime;
#endif
}

static void normalize_slashes(char* s) {
    for (; *s; ++s) {
        if (*s == '\\') *s = '/';
    }
}

/* Collapse empty ('//'), '.', and '..' segments in a forward-slash relative path
 * (clamped at root depth 0 so paths never escape above game/user root).
 * Prevents '/./' segments (e.g. Skyrim's 'C:\SKYRECOM\AppData\Local\Skyrim\.\Plugins.txt')
 * from missing in s_dir_cache, which intentionally omits '.' and '..' entries. */
static void canonicalize_rel_segments(const char* rel, char* out, size_t out_cap) {
    if (!out || out_cap == 0u) return;
    out[0] = '\0';
    if (!rel || !*rel) return;

    const char* seg_ptr[64];
    size_t      seg_len[64];
    size_t      depth = 0u;

    const char* p = rel;
    while (*p) {
        while (*p == '/') ++p;
        if (!*p) break;
        const char* start = p;
        while (*p && *p != '/') ++p;
        size_t len = (size_t)(p - start);
        if (len == 1u && start[0] == '.') {
            continue;
        }
        if (len == 2u && start[0] == '.' && start[1] == '.') {
            if (depth > 0u) --depth;
            continue;
        }
        if (depth < 64u) {
            seg_ptr[depth] = start;
            seg_len[depth] = len;
            ++depth;
        }
    }

    size_t pos = 0u;
    for (size_t i = 0u; i < depth; ++i) {
        if (i > 0u) {
            if (pos + 1u >= out_cap) break;
            out[pos++] = '/';
        }
        size_t copy = seg_len[i];
        if (pos + copy >= out_cap) copy = out_cap - 1u - pos;
        if (copy > 0u) {
            memcpy(out + pos, seg_ptr[i], copy);
            pos += copy;
        }
    }
    out[pos] = '\0';
}

static int ascii_strncasecmp(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca != cb) return ca - cb;
        if (ca == 0) return 0;
    }
    return 0;
}

static int ascii_strcasecmp_local(const char* a, const char* b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static uint64_t unix_sec_to_filetime(time_t sec) {
    uint64_t s = (sec > 0) ? (uint64_t)sec : 0ULL;
    return (s + 11644473600ULL) * 10000000ULL;
}

int skyrecom_vfs_init(const char* game_root_path) {
    vfs_lock();
    memset(s_files, 0, sizeof(s_files));
    memset(s_finders, 0, sizeof(s_finders));
    ini_cache_invalidate_all_locked();
    vfs_dir_cache_invalidate_all();
    if (game_root_path && *game_root_path) {
        strncpy(s_game_root, game_root_path, sizeof(s_game_root) - 1);
        s_game_root[sizeof(s_game_root) - 1] = '\0';
    } else {
        strcpy(s_game_root, ".");
    }
    normalize_slashes(s_game_root);
    size_t glen = strlen(s_game_root);
    while (glen > 1 && s_game_root[glen - 1] == '/') {
        s_game_root[--glen] = '\0';
    }
    if (s_user_root[0] == '\0') {
        snprintf(s_user_root, sizeof(s_user_root), "%s/SKYRECOM", s_game_root);
    }
    vfs_unlock();
    return 0;
}

void skyrecom_vfs_set_user_root(const char* user_root_path) {
    if (!user_root_path || !*user_root_path) return;
    vfs_lock();
    strncpy(s_user_root, user_root_path, sizeof(s_user_root) - 1);
    s_user_root[sizeof(s_user_root) - 1] = '\0';
    normalize_slashes(s_user_root);
    size_t ulen = strlen(s_user_root);
    while (ulen > 1 && s_user_root[ulen - 1] == '/') {
        s_user_root[--ulen] = '\0';
    }
    vfs_unlock();
}

const char* skyrecom_vfs_get_game_root(void) { return s_game_root; }
const char* skyrecom_vfs_get_user_root(void) { return s_user_root; }

void skyrecom_vfs_cleanup(void) {
    vfs_lock();
    for (int i = 0; i < MAX_VFS_FILES; ++i) {
        if (s_files[i].in_use) {
            if (s_files[i].fp) {
                fclose(s_files[i].fp);
                s_files[i].fp = NULL;
            }
            if (s_files[i].mem_buf) {
                free(s_files[i].mem_buf);
                s_files[i].mem_buf = NULL;
                s_files[i].mem_size = 0u;
                s_files[i].mem_pos = 0u;
            }
            s_files[i].in_use = 0;
        }
    }
    for (int i = 0; i < MAX_VFS_FINDERS; ++i) {
        if (s_finders[i].in_use) {
#if defined(_WIN32)
            if (s_finders[i].hFind != INVALID_HANDLE_VALUE) FindClose(s_finders[i].hFind);
#else
            if (s_finders[i].dirp) closedir(s_finders[i].dirp);
            if (s_finders[i].snap) { free(s_finders[i].snap); s_finders[i].snap = NULL; }
            s_finders[i].snap_count = 0;
            s_finders[i].snap_pos = 0;
#endif
            s_finders[i].in_use = 0;
        }
    }
    ini_cache_invalidate_all_locked();
    vfs_ro_cache_invalidate_all_locked();
    vfs_dir_cache_invalidate_all();
    vfs_unlock();
}

#if !defined(_WIN32)
/* High-speed O(1) thread-safe directory + metadata LRU cache designed for Android FUSE.
 * Eliminates the 15x-BSA loose-file stat()/opendir() storm in BSArchive::CheckLooseFiles
 * (sub_00A539E0 / sub_00A5A870) and zero-syscalls negative loose-file probes before BSAs. */
#define VFS_DIR_CACHE_SLOTS        4096
#define VFS_DIR_HASH_BUCKETS       8192
#define VFS_DIR_MAX_ENTRIES        65536u

typedef struct {
    char*    name;
    uint32_t name_hash;
    uint8_t  is_dir;   /* 0=file, 1=dir, 2=unknown (DT_UNKNOWN/DT_LNK) */
    uint8_t  has_stat; /* 0=not yet statted, 1=size/times valid */
    uint64_t size;
    time_t   ctime;
    time_t   atime;
    time_t   mtime;
} vfs_dir_entry_t;

typedef struct {
    uint32_t         gen;
    uint32_t         path_hash;
    uint64_t         stamp;
    char             dir_path[512];
    int              exists;       /* 0 = opendir failed (negative cache), 1 = valid */
    int              complete;     /* 1 = all entries cached, 0 = truncated */
    vfs_dir_entry_t* entries;
    size_t           count;
    int32_t*         ent_hash_idx; /* open-addressed table when count > 16 */
    uint32_t         ent_hash_mask;
} vfs_dir_cache_slot_t;

static pthread_mutex_t      s_dir_cache_mtx = PTHREAD_MUTEX_INITIALIZER;
static vfs_dir_cache_slot_t s_dir_cache[VFS_DIR_CACHE_SLOTS];
static int16_t              s_dir_hash_idx[VFS_DIR_HASH_BUCKETS]; /* slot+1, 0=empty */
static int                  s_dir_hash_inited = 0;
static uint32_t             s_dir_hash_gen = 0u;
static uint64_t             s_dir_cache_clock = 1ULL;

static inline uint32_t vfs_fnv1a_str(const char* s) {
    uint32_t h = 2166136261u;
    for (const unsigned char* p = (const unsigned char*)s; *p; ++p) {
        h ^= (uint32_t)(*p);
        h *= 16777619u;
    }
    return h;
}

static inline uint32_t vfs_fnv1a_ascii_lower(const char* s) {
    uint32_t h = 2166136261u;
    for (const unsigned char* p = (const unsigned char*)s; *p; ++p) {
        unsigned char c = *p;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + ('a' - 'A'));
        h ^= (uint32_t)c;
        h *= 16777619u;
    }
    return h;
}

static void dir_cache_free_slot_locked(vfs_dir_cache_slot_t* s) {
    if (s->entries) {
        for (size_t i = 0; i < s->count; ++i) free(s->entries[i].name);
        free(s->entries);
        s->entries = NULL;
    }
    if (s->ent_hash_idx) {
        free(s->ent_hash_idx);
        s->ent_hash_idx = NULL;
    }
    s->ent_hash_mask = 0;
    s->count = 0;
    s->gen = 0;
    s->path_hash = 0;
    s->exists = 0;
    s->complete = 0;
}

static void dir_cache_rebuild_dir_hash_locked(uint32_t cur_gen) {
    memset(s_dir_hash_idx, 0, sizeof(s_dir_hash_idx));
    for (int i = 0; i < VFS_DIR_CACHE_SLOTS; ++i) {
        if (s_dir_cache[i].gen != cur_gen) continue;
        uint32_t b = s_dir_cache[i].path_hash & (VFS_DIR_HASH_BUCKETS - 1u);
        while (s_dir_hash_idx[b] != 0) {
            b = (b + 1u) & (VFS_DIR_HASH_BUCKETS - 1u);
        }
        s_dir_hash_idx[b] = (int16_t)(i + 1);
    }
    s_dir_hash_gen = cur_gen;
    s_dir_hash_inited = 1;
}

static void dir_cache_build_entry_hash_locked(vfs_dir_cache_slot_t* s) {
    if (s->count <= 16u) return;
    uint32_t sz = 32u;
    while (sz < (uint32_t)(s->count * 2u) && sz < (1u << 18)) sz <<= 1;
    int32_t* tbl = (int32_t*)calloc(sz, sizeof(int32_t));
    if (!tbl) return;
    uint32_t mask = sz - 1u;
    for (size_t i = 0; i < s->count; ++i) {
        uint32_t b = s->entries[i].name_hash & mask;
        while (tbl[b] != 0) b = (b + 1u) & mask;
        tbl[b] = (int32_t)(i + 1u);
    }
    s->ent_hash_idx = tbl;
    s->ent_hash_mask = mask;
}

static int dir_cache_find_slot_locked(const char* dir_path, uint32_t p_hash, uint32_t cur_gen) {
    if (!s_dir_hash_inited || s_dir_hash_gen != cur_gen) {
        dir_cache_rebuild_dir_hash_locked(cur_gen);
    }
    uint32_t b = p_hash & (VFS_DIR_HASH_BUCKETS - 1u);
    for (uint32_t probe = 0; probe < VFS_DIR_HASH_BUCKETS; ++probe) {
        int16_t v = s_dir_hash_idx[b];
        if (v == 0) return -1;
        int idx = (int)v - 1;
        if (s_dir_cache[idx].gen == cur_gen &&
            s_dir_cache[idx].path_hash == p_hash &&
            strcmp(s_dir_cache[idx].dir_path, dir_path) == 0) {
            return idx;
        }
        b = (b + 1u) & (VFS_DIR_HASH_BUCKETS - 1u);
    }
    return -1;
}

static int dir_cache_get_or_load_locked(const char* dir_path, uint32_t cur_gen) {
    uint32_t p_hash = vfs_fnv1a_str(dir_path);
    int found = dir_cache_find_slot_locked(dir_path, p_hash, cur_gen);
    if (found >= 0) {
        s_dir_cache[found].stamp = ++s_dir_cache_clock;
        return found;
    }

    int victim = 0;
    uint64_t oldest = UINT64_MAX;
    int evicted_live = 0;
    for (int i = 0; i < VFS_DIR_CACHE_SLOTS; ++i) {
        if (s_dir_cache[i].gen != cur_gen) {
            victim = i;
            oldest = 0ULL;
            break;
        }
        if (s_dir_cache[i].stamp < oldest) {
            oldest = s_dir_cache[i].stamp;
            victim = i;
        }
    }
    if (s_dir_cache[victim].gen == cur_gen) evicted_live = 1;

    vfs_dir_cache_slot_t* s = &s_dir_cache[victim];
    dir_cache_free_slot_locked(s);
    snprintf(s->dir_path, sizeof(s->dir_path), "%s", dir_path);
    s->path_hash = p_hash;
    s->gen = cur_gen;
    s->stamp = ++s_dir_cache_clock;

    DIR* d = opendir(dir_path);
    if (!d) {
        s->exists = 0;
        s->complete = 1;
    } else {
        s->exists = 1;
        s->complete = 1;
        size_t cap = 64u;
        s->entries = (vfs_dir_entry_t*)malloc(cap * sizeof(vfs_dir_entry_t));
        struct dirent* ent;
        while (s->entries && (ent = readdir(d)) != NULL) {
            if (ent->d_name[0] == '.' &&
                (ent->d_name[1] == '\0' || (ent->d_name[1] == '.' && ent->d_name[2] == '\0'))) {
                continue;
            }
            if (s->count >= VFS_DIR_MAX_ENTRIES) {
                s->complete = 0;
                break;
            }
            if (s->count >= cap) {
                size_t ncap = cap * 2u;
                vfs_dir_entry_t* ne = (vfs_dir_entry_t*)realloc(s->entries, ncap * sizeof(vfs_dir_entry_t));
                if (!ne) { s->complete = 0; break; }
                s->entries = ne;
                cap = ncap;
            }
            size_t nlen = strlen(ent->d_name);
            char* cp = (char*)malloc(nlen + 1u);
            if (!cp) { s->complete = 0; break; }
            memcpy(cp, ent->d_name, nlen + 1u);
            vfs_dir_entry_t* e = &s->entries[s->count++];
            e->name = cp;
            e->name_hash = vfs_fnv1a_ascii_lower(cp);
#ifdef DT_DIR
            if (ent->d_type == DT_DIR) e->is_dir = 1u;
            else if (ent->d_type == DT_REG) e->is_dir = 0u;
            else e->is_dir = 2u;
#else
            e->is_dir = 2u;
#endif
            e->has_stat = 0u;
            e->size = 0u;
            e->ctime = 0;
            e->atime = 0;
            e->mtime = 0;
        }
        closedir(d);
        dir_cache_build_entry_hash_locked(s);
    }

    if (evicted_live) {
        dir_cache_rebuild_dir_hash_locked(cur_gen);
    } else {
        uint32_t b = p_hash & (VFS_DIR_HASH_BUCKETS - 1u);
        while (s_dir_hash_idx[b] != 0) b = (b + 1u) & (VFS_DIR_HASH_BUCKETS - 1u);
        s_dir_hash_idx[b] = (int16_t)(victim + 1);
    }
    return victim;
}

static int dir_cache_lookup_entry_locked(const vfs_dir_cache_slot_t* s, const char* tok, uint32_t t_hash) {
    if (!s->exists || s->count == 0u) return -1;
    if (s->ent_hash_idx && s->ent_hash_mask > 0u) {
        uint32_t mask = s->ent_hash_mask;
        uint32_t b = t_hash & mask;
        for (;;) {
            int32_t v = s->ent_hash_idx[b];
            if (v == 0) return -1;
            size_t idx = (size_t)(v - 1);
            if (s->entries[idx].name_hash == t_hash &&
                ascii_strcasecmp_local(s->entries[idx].name, tok) == 0) {
                return (int)idx;
            }
            b = (b + 1u) & mask;
        }
    }
    for (size_t i = 0; i < s->count; ++i) {
        if (s->entries[i].name_hash == t_hash &&
            ascii_strcasecmp_local(s->entries[i].name, tok) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int dir_cache_ensure_stat_locked(vfs_dir_cache_slot_t* s, size_t idx) {
    vfs_dir_entry_t* e = &s->entries[idx];
    if (e->has_stat) return 1;
    char full[768];
    snprintf(full, sizeof(full), "%s/%s", s->dir_path, e->name);
    struct stat st;
    if (stat(full, &st) != 0) return 0;
    e->is_dir = S_ISDIR(st.st_mode) ? 1u : 0u;
    e->size   = (uint64_t)st.st_size;
    e->ctime  = st.st_ctime;
    e->atime  = st.st_atime;
    e->mtime  = st.st_mtime;
    e->has_stat = 1u;
    return 1;
}

static void vfs_dir_cache_invalidate_all(void) {
    pthread_mutex_lock(&s_dir_cache_mtx);
    uint32_t ng = __atomic_add_fetch(&s_dir_cache_gen, 1u, __ATOMIC_RELEASE);
    if (ng == 0u) ng = __atomic_add_fetch(&s_dir_cache_gen, 1u, __ATOMIC_RELEASE);
    for (int i = 0; i < VFS_DIR_CACHE_SLOTS; ++i) {
        dir_cache_free_slot_locked(&s_dir_cache[i]);
    }
    memset(s_dir_hash_idx, 0, sizeof(s_dir_hash_idx));
    s_dir_hash_gen = ng;
    s_dir_hash_inited = 1;
    pthread_mutex_unlock(&s_dir_cache_mtx);
}

static void vfs_dir_cache_invalidate_dir(const char* dir_path) {
    if (!dir_path || !*dir_path) return;
    pthread_mutex_lock(&s_dir_cache_mtx);
    uint32_t cur_gen = __atomic_load_n(&s_dir_cache_gen, __ATOMIC_ACQUIRE);
    uint32_t p_hash = vfs_fnv1a_str(dir_path);
    int idx = dir_cache_find_slot_locked(dir_path, p_hash, cur_gen);
    if (idx >= 0) {
        dir_cache_free_slot_locked(&s_dir_cache[idx]);
        dir_cache_rebuild_dir_hash_locked(cur_gen);
    }
    pthread_mutex_unlock(&s_dir_cache_mtx);
}

static void vfs_dir_cache_invalidate_parent(const char* file_path) {
    if (!file_path || !*file_path) return;
    const char* slash = strrchr(file_path, '/');
    if (!slash) return;
    char parent[512];
    size_t plen = (size_t)(slash - file_path);
    if (plen == 0) { strcpy(parent, "/"); }
    else {
        if (plen >= sizeof(parent)) plen = sizeof(parent) - 1;
        memcpy(parent, file_path, plen);
        parent[plen] = '\0';
    }
    vfs_dir_cache_invalidate_dir(parent);
}

/* Returns: 1 = matched (exact name copied to out_name), 0 = definitely absent, -1 = truncated fallback */
static int dir_cache_find_ci(const char* dir_path, const char* tok, char* out_name, size_t out_cap, int* out_is_dir) {
    uint32_t cur_gen = __atomic_load_n(&s_dir_cache_gen, __ATOMIC_ACQUIRE);
    uint32_t t_hash = vfs_fnv1a_ascii_lower(tok);
    pthread_mutex_lock(&s_dir_cache_mtx);
    int slot_idx = dir_cache_get_or_load_locked(dir_path, cur_gen);
    vfs_dir_cache_slot_t* s = &s_dir_cache[slot_idx];
    if (!s->exists) {
        pthread_mutex_unlock(&s_dir_cache_mtx);
        return 0;
    }
    int ei = dir_cache_lookup_entry_locked(s, tok, t_hash);
    if (ei >= 0) {
        vfs_dir_entry_t* e = &s->entries[ei];
        if (out_is_dir) {
            if (e->is_dir == 2u) dir_cache_ensure_stat_locked(s, (size_t)ei);
            *out_is_dir = (e->is_dir == 1u) ? 1 : (e->is_dir == 0u ? 0 : -1);
        }
        snprintf(out_name, out_cap, "%s", e->name);
        pthread_mutex_unlock(&s_dir_cache_mtx);
        return 1;
    }
    int complete = s->complete;
    pthread_mutex_unlock(&s_dir_cache_mtx);
    return complete ? 0 : -1;
}

static int dir_cache_get_entry_stat(const char* full_path, int* out_is_dir, uint64_t* out_size,
                                    time_t* out_ct, time_t* out_at, time_t* out_mt) {
    const char* slash = strrchr(full_path, '/');
    if (!slash || slash == full_path) return 0;
    char dir_path[512];
    size_t dlen = (size_t)(slash - full_path);
    if (dlen >= sizeof(dir_path)) return 0;
    memcpy(dir_path, full_path, dlen);
    dir_path[dlen] = '\0';
    const char* name = slash + 1;
    if (!*name) return 0;

    uint32_t cur_gen = __atomic_load_n(&s_dir_cache_gen, __ATOMIC_ACQUIRE);
    uint32_t t_hash = vfs_fnv1a_ascii_lower(name);
    pthread_mutex_lock(&s_dir_cache_mtx);
    int slot_idx = dir_cache_get_or_load_locked(dir_path, cur_gen);
    vfs_dir_cache_slot_t* s = &s_dir_cache[slot_idx];
    if (!s->exists) {
        pthread_mutex_unlock(&s_dir_cache_mtx);
        return 0;
    }
    int ei = dir_cache_lookup_entry_locked(s, name, t_hash);
    if (ei < 0) {
        pthread_mutex_unlock(&s_dir_cache_mtx);
        return 0;
    }
    if (!dir_cache_ensure_stat_locked(s, (size_t)ei)) {
        pthread_mutex_unlock(&s_dir_cache_mtx);
        return 0;
    }
    vfs_dir_entry_t* e = &s->entries[ei];
    if (out_is_dir) *out_is_dir = (e->is_dir == 1u) ? 1 : 0;
    if (out_size)   *out_size   = e->size;
    if (out_ct)     *out_ct     = e->ctime;
    if (out_at)     *out_at     = e->atime;
    if (out_mt)     *out_mt     = e->mtime;
    pthread_mutex_unlock(&s_dir_cache_mtx);
    return 1;
}
#endif

/* Case-insensitive path refinement backed purely by O(1) s_dir_cache (ZERO upfront FUSE stat!).
 * out_exists: 1=confirmed present, 0=confirmed absent, -1=unknown/fallback
 * out_is_dir: 1=dir, 0=file, -1=unknown */
static void posix_ci_refine_ex(const char* root_prefix, char* full_path, size_t max_len,
                               int* out_exists, int* out_is_dir) {
    if (out_exists) *out_exists = -1;
    if (out_is_dir) *out_is_dir = -1;
#if defined(_WIN32)
    (void)root_prefix; (void)full_path; (void)max_len;
#else
    size_t rlen = strlen(root_prefix);
    if (strncmp(full_path, root_prefix, rlen) != 0) return;
    const char* rel = full_path + rlen;
    if (*rel == '/') rel++;
    char tmp_rel[512];
    canonicalize_rel_segments(rel, tmp_rel, sizeof(tmp_rel));
    if (!tmp_rel[0]) {
        snprintf(full_path, max_len, "%s", root_prefix);
        if (out_exists) *out_exists = 1;
        if (out_is_dir) *out_is_dir = 1;
        return;
    }

    char rebuilt[512];
    snprintf(rebuilt, sizeof(rebuilt), "%s", root_prefix);
    char* saveptr = NULL;
    char* tok = strtok_r(tmp_rel, "/", &saveptr);
    int missing_prefix = 0;
    int uncertain = 0;
    int last_is_dir = 1;
    while (tok) {
        size_t cur_len = strlen(rebuilt);
        if (missing_prefix) {
            snprintf(rebuilt + cur_len, sizeof(rebuilt) - cur_len, "/%s", tok);
            tok = strtok_r(NULL, "/", &saveptr);
            continue;
        }
        char matched_name[256];
        int is_d = -1;
        int hit = dir_cache_find_ci(rebuilt, tok, matched_name, sizeof(matched_name), &is_d);
        if (hit == 1) {
            snprintf(rebuilt + cur_len, sizeof(rebuilt) - cur_len, "/%s", matched_name);
            last_is_dir = is_d;
        } else if (hit == 0) {
            /* Entry confirmed absent in cached directory listing — ZERO FUSE syscalls! */
            snprintf(rebuilt + cur_len, sizeof(rebuilt) - cur_len, "/%s", tok);
            missing_prefix = 1;
        } else {
            /* Rare fallback for directories exceeding VFS_DIR_MAX_ENTRIES */
            uncertain = 1;
            DIR* d = opendir(rebuilt);
            int matched = 0;
            if (d) {
                struct dirent* ent;
                while ((ent = readdir(d)) != NULL) {
                    if (ascii_strcasecmp_local(ent->d_name, tok) == 0) {
                        snprintf(rebuilt + cur_len, sizeof(rebuilt) - cur_len, "/%s", ent->d_name);
                        matched = 1;
                        break;
                    }
                }
                closedir(d);
            }
            if (!matched) {
                snprintf(rebuilt + cur_len, sizeof(rebuilt) - cur_len, "/%s", tok);
                missing_prefix = 1;
            }
            last_is_dir = -1;
        }
        tok = strtok_r(NULL, "/", &saveptr);
    }
    snprintf(full_path, max_len, "%s", rebuilt);
    if (!uncertain) {
        if (missing_prefix) {
            if (out_exists) *out_exists = 0;
            if (out_is_dir) *out_is_dir = 0;
        } else {
            if (out_exists) *out_exists = 1;
            if (out_is_dir) *out_is_dir = last_is_dir;
        }
    }
#endif
}

static void posix_ci_refine(const char* root_prefix, char* full_path, size_t max_len) {
    posix_ci_refine_ex(root_prefix, full_path, max_len, NULL, NULL);
}

static int skyrecom_vfs_resolve_path_ex(const char* win_path, char* out_native_path, size_t max_len,
                                        int* out_exists, int* out_is_dir) {
    if (out_exists) *out_exists = -1;
    if (out_is_dir) *out_is_dir = -1;
    if (!win_path || !out_native_path || max_len == 0) return -1;

    char norm[512];
    strncpy(norm, win_path, sizeof(norm) - 1);
    norm[sizeof(norm) - 1] = '\0';
    normalize_slashes(norm);

    /* 1. If already rooted inside s_game_root or s_user_root, keep directly (no double-prefix) */
    size_t gr_len = strlen(s_game_root);
    if (gr_len > 1 && ascii_strncasecmp(norm, s_game_root, gr_len) == 0 &&
        (norm[gr_len] == '\0' || norm[gr_len] == '/')) {
        char tail[512];
        canonicalize_rel_segments(norm + gr_len, tail, sizeof(tail));
        if (tail[0]) snprintf(out_native_path, max_len, "%s/%s", s_game_root, tail);
        else         snprintf(out_native_path, max_len, "%s", s_game_root);
        posix_ci_refine_ex(s_game_root, out_native_path, max_len, out_exists, out_is_dir);
        return 0;
    }
    size_t ur_len = strlen(s_user_root);
    if (ur_len > 1 && ascii_strncasecmp(norm, s_user_root, ur_len) == 0 &&
        (norm[ur_len] == '\0' || norm[ur_len] == '/')) {
        char tail[512];
        canonicalize_rel_segments(norm + ur_len, tail, sizeof(tail));
        if (tail[0]) snprintf(out_native_path, max_len, "%s/%s", s_user_root, tail);
        else         snprintf(out_native_path, max_len, "%s", s_user_root);
        posix_ci_refine_ex(s_user_root, out_native_path, max_len, out_exists, out_is_dir);
        return 0;
    }

    /* 2. Strip drive letter (e.g. C:/ or D:/) and canonicalize '.', '..', and '//' segments */
    const char* raw_p = norm;
    if (isalpha((unsigned char)raw_p[0]) && raw_p[1] == ':') {
        raw_p += 2;
    }
    while (*raw_p == '/') raw_p++;

    char canon[512];
    canonicalize_rel_segments(raw_p, canon, sizeof(canon));
    const char* p = canon;

    /* 2b. Strip virtual install-dir alias "Skyrim/" (e.g. C:\Skyrim\Data\... -> Data\...) */
    if (ascii_strncasecmp(p, "Skyrim/", 7) == 0) {
        p += 7;
    } else if (ascii_strcasecmp_local(p, "Skyrim") == 0) {
        p = "";
    }

    /* 3. Redirect canonical SKYRECOM / SkyrimUserData / Documents / AppData paths into s_user_root */
    int is_user = 0;
    if (ascii_strncasecmp(p, "SkyrimUserData/", 15) == 0 || ascii_strcasecmp_local(p, "SkyrimUserData") == 0) {
        p = (strlen(p) > 14) ? (p + 15) : "";
        is_user = 1;
    } else if (ascii_strncasecmp(p, "SKYRECOM/", 9) == 0 || ascii_strcasecmp_local(p, "SKYRECOM") == 0) {
        p = (strlen(p) > 8) ? (p + 9) : "";
        is_user = 1;
    }

    if (ascii_strncasecmp(p, "Documents/My Games/Skyrim/", 26) == 0 ||
        ascii_strcasecmp_local(p, "Documents/My Games/Skyrim") == 0) {
        const char* rest = (strlen(p) > 25) ? (p + 26) : "";
        if (*rest) snprintf(out_native_path, max_len, "%s/Documents/Skyrim/%s", s_user_root, rest);
        else       snprintf(out_native_path, max_len, "%s/Documents/Skyrim", s_user_root);
        posix_ci_refine_ex(s_user_root, out_native_path, max_len, out_exists, out_is_dir);
        return 0;
    }
    /* Prevent empty useless SKYRECOM/Documents/My Games/ folder from being created on disk */
    if (ascii_strcasecmp_local(p, "Documents/My Games") == 0 ||
        ascii_strcasecmp_local(p, "Documents/My Games/") == 0) {
        snprintf(out_native_path, max_len, "%s/Documents", s_user_root);
        posix_ci_refine_ex(s_user_root, out_native_path, max_len, out_exists, out_is_dir);
        return 0;
    }
    if (ascii_strncasecmp(p, "Documents/Skyrim/", 17) == 0 ||
        ascii_strcasecmp_local(p, "Documents/Skyrim") == 0 ||
        ascii_strncasecmp(p, "Documents/", 10) == 0 ||
        ascii_strcasecmp_local(p, "Documents") == 0) {
        snprintf(out_native_path, max_len, "%s/%s", s_user_root, p);
        posix_ci_refine_ex(s_user_root, out_native_path, max_len, out_exists, out_is_dir);
        return 0;
    }
    if (ascii_strncasecmp(p, "AppData/Local/Skyrim/", 21) == 0 ||
        ascii_strcasecmp_local(p, "AppData/Local/Skyrim") == 0 ||
        ascii_strncasecmp(p, "AppData/", 8) == 0 ||
        ascii_strcasecmp_local(p, "AppData") == 0) {
        snprintf(out_native_path, max_len, "%s/%s", s_user_root, p);
        posix_ci_refine_ex(s_user_root, out_native_path, max_len, out_exists, out_is_dir);
        return 0;
    }
    if (ascii_strcasecmp_local(p, "Plugins.txt") == 0) {
        snprintf(out_native_path, max_len, "%s/AppData/Local/Skyrim/plugins.txt", s_user_root);
        posix_ci_refine_ex(s_user_root, out_native_path, max_len, out_exists, out_is_dir);
        return 0;
    }
    if (ascii_strcasecmp_local(p, "DLCList.txt") == 0) {
        snprintf(out_native_path, max_len, "%s/AppData/Local/Skyrim/DLCList.txt", s_user_root);
        posix_ci_refine_ex(s_user_root, out_native_path, max_len, out_exists, out_is_dir);
        return 0;
    }
    if (is_user) {
        if (*p) snprintf(out_native_path, max_len, "%s/%s", s_user_root, p);
        else    snprintf(out_native_path, max_len, "%s", s_user_root);
        posix_ci_refine_ex(s_user_root, out_native_path, max_len, out_exists, out_is_dir);
        return 0;
    }

    if (*p == '\0') {
        snprintf(out_native_path, max_len, "%s", s_game_root);
        if (out_exists) *out_exists = 1;
        if (out_is_dir) *out_is_dir = 1;
    } else {
        snprintf(out_native_path, max_len, "%s/%s", s_game_root, p);
        posix_ci_refine_ex(s_game_root, out_native_path, max_len, out_exists, out_is_dir);
    }
    return 0;
}

int skyrecom_vfs_resolve_path(const char* win_path, char* out_native_path, size_t max_len) {
    return skyrecom_vfs_resolve_path_ex(win_path, out_native_path, max_len, NULL, NULL);
}

static void ensure_parent_dirs(const char* path) {
    char tmp[512];
    strncpy(tmp, path, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = '\0';
    for (char* q = tmp + 1; *q; ++q) {
        if (*q == '/') {
            *q = '\0';
#if defined(_WIN32)
            if (!(strlen(tmp) == 2 && tmp[1] == ':')) _mkdir(tmp);
#else
            mkdir(tmp, 0755);
#endif
            *q = '/';
        }
    }
}

/* Fallback ONLY on Skyrim's Step-3 last-resort root paths:
 *   1. <GameRoot>/STRINGS/<Plugin>_<Lang>.(STRINGS|DLSTRINGS|ILSTRINGS) -> Data/Strings/<Plugin>_English.<ext>
 *   2. <GameRoot>/Interface/Translate_<Lang>.txt                        -> Data/Interface/Translate_ENGLISH.txt
 *   3. <GameRoot>/Interface/Translations/<Mod>_<Lang>.txt               -> Data/Interface/Translations/<Mod>_ENGLISH.txt
 * BSResource (sub_00A3F810) only tries these root paths AFTER both Data/<rel> AND all BSAs failed.
 * Invoked from resolve_read_path() (GetFileAttributesA, GetFileAttributesExA, CreateFileA) and
 * skyrecom_find_first_file_a(), preserving real translated loose/BSA files while preventing
 * fatal NULL-deref crashes in sub_00468660 (Update_<Lang>.STRINGS) and raw '$TOKEN' menu labels
 * in Scaleform when only Data/Interface/Translate_ENGLISH.txt is installed. */
static int try_resolve_localized_string_fallback(const char* resolved, char* out, size_t out_cap) {
    if (!resolved || !out || out_cap < 32u || s_game_root[0] == '\0') return 0;
    size_t root_len = strlen(s_game_root);
    if (strncmp(resolved, s_game_root, root_len) != 0 || resolved[root_len] != '/') return 0;
    const char* rel = resolved + root_len + 1;

    int kind = 0; /* 1=STRINGS, 2=Interface/Translate_, 3=Interface/Translations/ */
    const char* fname = NULL;
    if (ascii_strncasecmp(rel, "STRINGS/", 8u) == 0) {
        kind = 1;
        fname = rel + 8u;
    } else if (ascii_strncasecmp(rel, "Interface/Translations/", 23u) == 0) {
        kind = 3;
        fname = rel + 23u;
    } else if (ascii_strncasecmp(rel, "Interface/", 10u) == 0) {
        kind = 2;
        fname = rel + 10u;
    } else {
        return 0;
    }
    if (strchr(fname, '/') != NULL) return 0;

    const char* dot = strrchr(fname, '.');
    if (!dot) return 0;
    if (kind == 1) {
        if (ascii_strcasecmp_local(dot, ".strings") != 0 &&
            ascii_strcasecmp_local(dot, ".dlstrings") != 0 &&
            ascii_strcasecmp_local(dot, ".ilstrings") != 0) {
            return 0;
        }
    } else {
        if (ascii_strcasecmp_local(dot, ".txt") != 0) return 0;
        if (kind == 2 && ascii_strncasecmp(fname, "Translate_", 10u) != 0) return 0;
    }

    const char* under = NULL;
    for (const char* q = fname; q < dot; ++q) {
        if (*q == '_') under = q;
    }
    if (!under || under == fname) return 0;
    size_t lang_len = (size_t)(dot - (under + 1));
    if (lang_len == 7u && ascii_strncasecmp(under + 1, "english", 7u) == 0) return 0;

    /* Never override if the requested file actually exists on disk. */
#if defined(_WIN32)
    {
        DWORD orig_attr = GetFileAttributesA(resolved);
        if (orig_attr != INVALID_FILE_ATTRIBUTES && !(orig_attr & FILE_ATTRIBUTE_DIRECTORY)) return 0;
    }
#else
    {
        struct stat orig_st;
        if (stat(resolved, &orig_st) == 0 && !S_ISDIR(orig_st.st_mode)) return 0;
    }
#endif

    size_t prefix_len = (size_t)(under - fname);
    if (prefix_len >= 128u) return 0;
    char prefix[128];
    memcpy(prefix, fname, prefix_len);
    prefix[prefix_len] = '\0';

    int n = 0;
    if (kind == 1) {
        n = snprintf(out, out_cap, "%s/Data/Strings/%s_English%s", s_game_root, prefix, dot);
    } else if (kind == 2) {
        n = snprintf(out, out_cap, "%s/Data/Interface/Translate_ENGLISH.txt", s_game_root);
    } else {
        n = snprintf(out, out_cap, "%s/Data/Interface/Translations/%s_ENGLISH.txt", s_game_root, prefix);
    }
    if (n < 0 || (size_t)n >= out_cap) return 0;
    posix_ci_refine(s_game_root, out, out_cap);
#if defined(_WIN32)
    DWORD attr = GetFileAttributesA(out);
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) return 0;
#else
    struct stat st;
    if (stat(out, &st) != 0 || S_ISDIR(st.st_mode)) return 0;
#endif
    fprintf(stderr, "[VFS:LANG_FALLBACK] Missing '%s' -> serving '%s'\n", rel, out);
    return 1;
}

static volatile int s_button_icon_theme = 0; /* 0=vanilla/stock Xbox (no override), 1=playstation, 2=nintendo, 3=xbox_custom */

void skyrecom_vfs_set_button_icon_theme(int theme) {
    if (theme != 1 && theme != 2 && theme != 3) theme = 0;
    __atomic_store_n(&s_button_icon_theme, theme, __ATOMIC_RELEASE);
}

void skyrecom_vfs_set_ps_gamepad_override(int enabled) {
    skyrecom_vfs_set_button_icon_theme(enabled ? 1 : 0);
}

/* Custom Virtual-Gamepad-Inspired Button Icon Asset Injection (zero writes inside Data/):
 * theme 0 = stock game Xbox icons (no VFS override);
 * theme 1 = playstation, 2 = nintendo, 3 = xbox (optional SKYRECOM Nordic styled Xbox pack). */
static const char* button_icon_theme_dir(int theme) {
    if (theme == 1) return "playstation";
    if (theme == 2) return "nintendo";
    if (theme == 3) return "xbox";
    return NULL;
}

static uint32_t s_btn_icon_log_count = 0u;
static volatile int s_large_fonts_enabled = 0;
static char s_exe_native_path[512] = {0};

void skyrecom_vfs_set_large_fonts(int enabled) {
    __atomic_store_n(&s_large_fonts_enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

void skyrecom_vfs_set_exe_path(const char* native_exe_path) {
    if (native_exe_path && native_exe_path[0]) {
        snprintf(s_exe_native_path, sizeof(s_exe_native_path), "%s", native_exe_path);
    } else {
        s_exe_native_path[0] = '\0';
    }
}

static int try_resolve_button_icon_dir(const char* resolved, char* out_cache_dir, size_t out_cap) {
    if (!resolved || !s_game_root[0]) return 0;
    size_t root_len = strlen(s_game_root);
    if (ascii_strncasecmp(resolved, s_game_root, root_len) != 0) return 0;
    const char* rel = resolved + root_len;
    while (*rel == '/' || *rel == '\\') rel++;

    int kind = 0; /* 1 = skyui, 2 = exported, 3 = racemenu */
    if (ascii_strcasecmp_local(rel, "Data/Interface/skyui") == 0 ||
        ascii_strcasecmp_local(rel, "Interface/skyui") == 0 ||
        ascii_strcasecmp_local(rel, "Data/Interface/exported/skyui") == 0 ||
        ascii_strcasecmp_local(rel, "Interface/exported/skyui") == 0) {
        kind = 1;
    } else if (ascii_strcasecmp_local(rel, "Data/Interface/exported") == 0 ||
               ascii_strcasecmp_local(rel, "Interface/exported") == 0) {
        kind = 2;
    } else if (ascii_strcasecmp_local(rel, "Data/Interface/racemenu") == 0 ||
               ascii_strcasecmp_local(rel, "Interface/racemenu") == 0) {
        kind = 3;
    } else {
        return 0;
    }

    int theme = __atomic_load_n(&s_button_icon_theme, __ATOMIC_ACQUIRE);
    const char* tdir = button_icon_theme_dir(theme);
    if (!tdir) return 0;
    char cache_dir[512];
    int n = snprintf(cache_dir, sizeof(cache_dir), "%s/SKYRECOM/Recomp/Cache/btn_icons/%s",
                     s_game_root, tdir);
    if (n <= 0 || (size_t)n >= sizeof(cache_dir)) return 0;
#if defined(_WIN32)
    struct _stat64 st;
    if (_stat64(cache_dir, &st) != 0 || !S_ISDIR(st.st_mode)) return 0;
#else
    struct stat st;
    if (stat(cache_dir, &st) != 0 || !S_ISDIR(st.st_mode)) return 0;
#endif
    if (out_cache_dir && out_cap > 0u) {
        snprintf(out_cache_dir, out_cap, "%s", cache_dir);
    }
    return kind;
}

/* Returns 1 if a user mod installed a loose menu file at Data/Interface/<base>.swf
 * (or Data/Interface/exported/<base>.swf), e.g. SkyHUD / Customizable UI Replacer /
 * Less Intrusive HUD installing Data/Interface/hudmenu.swf. When present, our virtual
 * Cache/btn_icons/<theme>/exported/<base>.gfx MUST NOT shadow the user's mod! */
static int has_loose_interface_mod_menu(const char* exp_name) {
    if (!exp_name || !exp_name[0] || !s_game_root[0]) return 0;
    size_t len = strlen(exp_name);
    if (len <= 4u || len >= 60u) return 0;
    char stem[64];
    size_t stem_len = len - 4u;
    memcpy(stem, exp_name, stem_len);
    stem[stem_len] = '\0';
    char probe[512];
    snprintf(probe, sizeof(probe), "%s/Data/Interface/%s.swf", s_game_root, stem);
#if defined(_WIN32)
    struct _stat64 st;
    if (_stat64(probe, &st) == 0 && !S_ISDIR(st.st_mode)) return 1;
    snprintf(probe, sizeof(probe), "%s/Data/Interface/exported/%s.swf", s_game_root, stem);
    if (_stat64(probe, &st) == 0 && !S_ISDIR(st.st_mode)) return 1;
    return 0;
#else
    int ex = 0, idir = 0;
    posix_ci_refine_ex(s_game_root, probe, sizeof(probe), &ex, &idir);
    if (ex == 1 && idir == 0) return 1;
    ex = 0; idir = 0;
    snprintf(probe, sizeof(probe), "%s/Data/Interface/exported/%s.swf", s_game_root, stem);
    posix_ci_refine_ex(s_game_root, probe, sizeof(probe), &ex, &idir);
    if (ex == 1 && idir == 0) return 1;
    return 0;
#endif
}

static int is_data_interface_dir(const char* resolved) {
    if (!resolved || !s_game_root[0]) return 0;
    size_t root_len = strlen(s_game_root);
    if (ascii_strncasecmp(resolved, s_game_root, root_len) != 0) return 0;
    const char* rel = resolved + root_len;
    while (*rel == '/' || *rel == '\\') rel++;
    return ascii_strcasecmp_local(rel, "Data/Interface") == 0 ||
           ascii_strcasecmp_local(rel, "Interface") == 0;
}

static int try_resolve_button_icon_override(const char* resolved, char* out, size_t out_cap) {
    if (!resolved || !out || out_cap < 48u || !s_game_root[0]) return 0;
    size_t root_len = strlen(s_game_root);
    if (ascii_strncasecmp(resolved, s_game_root, root_len) != 0) return 0;
    const char* rel = resolved + root_len;
    while (*rel == '/' || *rel == '\\') rel++;

    /* 0. Optional Large Font (Mobile) scaled SWF redirect (SKYRECOM/Recomp/Cache/large_fonts/fonts_*.swf) */
    if (__atomic_load_n(&s_large_fonts_enabled, __ATOMIC_ACQUIRE)) {
        const char* fswf = NULL;
        if (ascii_strncasecmp(rel, "Data/Interface/fonts_", 21) == 0) {
            fswf = rel + 15;
        } else if (ascii_strncasecmp(rel, "Interface/fonts_", 16) == 0) {
            fswf = rel + 10;
        }
        if (fswf && !strchr(fswf, '/') && !strchr(fswf, '\\')) {
            size_t flen = strlen(fswf);
            if (flen >= 10u && flen < 48u && ascii_strcasecmp_local(fswf + flen - 4u, ".swf") == 0) {
                char low[64];
                for (size_t i = 0; i < flen && i + 1 < sizeof(low); ++i) {
                    char c = fswf[i];
                    low[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
                }
                low[flen] = '\0';
                int n = snprintf(out, out_cap, "%s/SKYRECOM/Recomp/Cache/large_fonts/%s", s_game_root, low);
                if (n > 0 && (size_t)n < out_cap) {
#if defined(_WIN32)
                    struct _stat64 fst;
                    if (_stat64(out, &fst) == 0 && fst.st_size >= 128) {
#else
                    struct stat fst;
                    if (stat(out, &fst) == 0 && fst.st_size >= 128) {
#endif
                        fprintf(stderr, "[VFS:LARGE_FONT] '%s' -> '%s' (%lld B)\n", rel, out, (long long)fst.st_size);
                        return 1;
                    }
                }
            }
        }
    }

    int theme = __atomic_load_n(&s_button_icon_theme, __ATOMIC_ACQUIRE);
    const char* tdir = button_icon_theme_dir(theme);
    if (!tdir) return 0;

    /* 1. SkyUI/RaceMenu buttonart.swf / buttonart.gfx + patched skyui/*.swf */
    if (ascii_strcasecmp_local(rel, "Data/Interface/racemenu/buttonart.swf") == 0 ||
        ascii_strcasecmp_local(rel, "Interface/racemenu/buttonart.swf") == 0 ||
        ascii_strcasecmp_local(rel, "Data/Interface/racemenu/buttonart.gfx") == 0 ||
        ascii_strcasecmp_local(rel, "Interface/racemenu/buttonart.gfx") == 0) {
        int n = snprintf(out, out_cap, "%s/SKYRECOM/Recomp/Cache/btn_icons/%s/racemenu_buttonart.swf",
                         s_game_root, tdir);
        int found = 0;
        long long fsz = 0;
        if (n > 0 && (size_t)n < out_cap) {
#if defined(_WIN32)
            struct _stat64 st;
            if (_stat64(out, &st) == 0 && st.st_size >= 128) { found = 1; fsz = (long long)st.st_size; }
#else
            struct stat st;
            if (stat(out, &st) == 0 && st.st_size >= 128) { found = 1; fsz = (long long)st.st_size; }
#endif
        }
        if (!found) {
            n = snprintf(out, out_cap, "%s/SKYRECOM/Recomp/Cache/btn_icons/%s/skyui_buttonart.swf",
                         s_game_root, tdir);
            if (n > 0 && (size_t)n < out_cap) {
#if defined(_WIN32)
                struct _stat64 st;
                if (_stat64(out, &st) == 0 && st.st_size >= 128) { found = 1; fsz = (long long)st.st_size; }
#else
                struct stat st;
                if (stat(out, &st) == 0 && st.st_size >= 128) { found = 1; fsz = (long long)st.st_size; }
#endif
            }
        }
        if (!found) return 0;
        uint32_t lc = __atomic_fetch_add(&s_btn_icon_log_count, 1u, __ATOMIC_RELAXED);
        if (lc < 48u) {
            fprintf(stderr, "[VFS:BTN_ICON] theme=%s '%s' -> '%s' (%lld B)\n",
                    tdir, rel, out, fsz);
        }
        return 1;
    }

    if (ascii_strcasecmp_local(rel, "Data/Interface/skyui/buttonart.swf") == 0 ||
        ascii_strcasecmp_local(rel, "Interface/skyui/buttonart.swf") == 0 ||
        ascii_strcasecmp_local(rel, "Data/Interface/skyui/buttonart.gfx") == 0 ||
        ascii_strcasecmp_local(rel, "Interface/skyui/buttonart.gfx") == 0 ||
        ascii_strcasecmp_local(rel, "Data/Interface/exported/skyui/buttonart.swf") == 0 ||
        ascii_strcasecmp_local(rel, "Interface/exported/skyui/buttonart.swf") == 0 ||
        ascii_strcasecmp_local(rel, "Data/Interface/exported/skyui/buttonart.gfx") == 0 ||
        ascii_strcasecmp_local(rel, "Interface/exported/skyui/buttonart.gfx") == 0) {
        int n = snprintf(out, out_cap, "%s/SKYRECOM/Recomp/Cache/btn_icons/%s/skyui_buttonart.swf",
                         s_game_root, tdir);
        if (n <= 0 || (size_t)n >= out_cap) return 0;
#if defined(_WIN32)
        struct _stat64 st;
        if (_stat64(out, &st) != 0 || st.st_size < 128) return 0;
#else
        struct stat st;
        if (stat(out, &st) != 0 || st.st_size < 128) return 0;
#endif
        uint32_t lc = __atomic_fetch_add(&s_btn_icon_log_count, 1u, __ATOMIC_RELAXED);
        if (lc < 24u) {
            fprintf(stderr, "[VFS:BTN_ICON] theme=%s '%s' -> '%s' (%lld B)\n",
                    tdir, rel, out, (long long)st.st_size);
        }
        return 1;
    }

    const char* skyui_sub = NULL;
    if (ascii_strncasecmp(rel, "Data/Interface/skyui/", 21) == 0) {
        skyui_sub = rel + 21;
    } else if (ascii_strncasecmp(rel, "Interface/skyui/", 16) == 0) {
        skyui_sub = rel + 16;
    }
    if (skyui_sub && skyui_sub[0] && !strchr(skyui_sub, '/') && !strchr(skyui_sub, '\\')) {
        size_t slen = strlen(skyui_sub);
        if (slen > 4u && slen < 48u && ascii_strcasecmp_local(skyui_sub + slen - 4u, ".swf") == 0) {
#if defined(_WIN32)
            struct _stat64 orig_st;
            if (_stat64(resolved, &orig_st) == 0 && !S_ISDIR(orig_st.st_mode)) return 0;
#else
            struct stat orig_st;
            if (stat(resolved, &orig_st) == 0 && !S_ISDIR(orig_st.st_mode)) return 0;
#endif
            char low[64];
            for (size_t i = 0; i < slen && i + 1 < sizeof(low); ++i) {
                char c = skyui_sub[i];
                low[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
            }
            low[slen] = '\0';
            int n = snprintf(out, out_cap, "%s/SKYRECOM/Recomp/Cache/btn_icons/%s/skyui/%s",
                             s_game_root, tdir, low);
            if (n <= 0 || (size_t)n >= out_cap) return 0;
#if defined(_WIN32)
            struct _stat64 st;
            if (_stat64(out, &st) != 0 || st.st_size < 128) return 0;
#else
            struct stat st;
            if (stat(out, &st) != 0 || st.st_size < 128) return 0;
#endif
            uint32_t lc = __atomic_fetch_add(&s_btn_icon_log_count, 1u, __ATOMIC_RELAXED);
            if (lc < 32u) {
                fprintf(stderr, "[VFS:BTN_ICON] theme=%s '%s' -> '%s' (%lld B)\n",
                        tdir, rel, out, (long long)st.st_size);
            }
            return 1;
        }
    }

    /* 1b. Patched Scaleform exported .gfx / .swf menus (tutorialmenu.gfx, hudmenu.gfx, textentry.gfx,
     *     racesex_menu.gfx, racesex_menu.swf [RaceMenu], quest_journal.gfx) */
    const char* exp_gfx = NULL;
    if (ascii_strncasecmp(rel, "Data/Interface/exported/", 24) == 0) {
        exp_gfx = rel + 24;
    } else if (ascii_strncasecmp(rel, "Interface/exported/", 19) == 0) {
        exp_gfx = rel + 19;
    }
    if (exp_gfx && exp_gfx[0] && !strchr(exp_gfx, '/') && !strchr(exp_gfx, '\\')) {
        size_t elen = strlen(exp_gfx);
        int is_gfx_or_swf = (elen > 4u && elen < 48u &&
            (ascii_strcasecmp_local(exp_gfx + elen - 4u, ".gfx") == 0 ||
             ascii_strcasecmp_local(exp_gfx + elen - 4u, ".swf") == 0));
        if (is_gfx_or_swf) {
            int allow_over_loose = (ascii_strcasecmp_local(exp_gfx, "racesex_menu.swf") == 0);
            if (!allow_over_loose) {
#if defined(_WIN32)
                struct _stat64 orig_st;
                if (_stat64(resolved, &orig_st) == 0 && !S_ISDIR(orig_st.st_mode)) return 0;
#else
                struct stat orig_st;
                if (stat(resolved, &orig_st) == 0 && !S_ISDIR(orig_st.st_mode)) return 0;
#endif
                if (has_loose_interface_mod_menu(exp_gfx)) return 0;
            }
            char low[64];
            for (size_t i = 0; i < elen && i + 1 < sizeof(low); ++i) {
                char c = exp_gfx[i];
                low[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
            }
            low[elen] = '\0';
            int n = snprintf(out, out_cap, "%s/SKYRECOM/Recomp/Cache/btn_icons/%s/exported/%s",
                             s_game_root, tdir, low);
            if (n <= 0 || (size_t)n >= out_cap) return 0;
#if defined(_WIN32)
            struct _stat64 st;
            if (_stat64(out, &st) != 0 || st.st_size < 128) return 0;
#else
            struct stat st;
            if (stat(out, &st) != 0 || st.st_size < 128) return 0;
#endif
            uint32_t lc = __atomic_fetch_add(&s_btn_icon_log_count, 1u, __ATOMIC_RELAXED);
            if (lc < 32u) {
                fprintf(stderr, "[VFS:BTN_ICON] theme=%s '%s' -> '%s' (%lld B)\n",
                        tdir, rel, out, (long long)st.st_size);
            }
            return 1;
        }
    }

    /* 2. Vanilla Skyrim Scaleform exported 360_*.png.dds & ps3_*.png.dds button icons */
    const char* fname = NULL;
    int is_ps3_prefix = 0;
    if (ascii_strncasecmp(rel, "Data/Interface/exported/360_", 28) == 0) {
        fname = rel + 24;
    } else if (ascii_strncasecmp(rel, "Interface/exported/360_", 23) == 0) {
        fname = rel + 19;
    } else if (ascii_strncasecmp(rel, "Data/Interface/360_", 19) == 0) {
        fname = rel + 15;
    } else if (ascii_strncasecmp(rel, "Interface/360_", 14) == 0) {
        fname = rel + 10;
    } else if (ascii_strncasecmp(rel, "Data/Interface/exported/ps3_", 28) == 0) {
        fname = rel + 24;
        is_ps3_prefix = 1;
    } else if (ascii_strncasecmp(rel, "Interface/exported/ps3_", 23) == 0) {
        fname = rel + 19;
        is_ps3_prefix = 1;
    } else if (ascii_strncasecmp(rel, "Data/Interface/ps3_", 19) == 0) {
        fname = rel + 15;
        is_ps3_prefix = 1;
    } else if (ascii_strncasecmp(rel, "Interface/ps3_", 14) == 0) {
        fname = rel + 10;
        is_ps3_prefix = 1;
    }
    if (fname && fname[0]) {
        /* Sanitize: no path separators, must end in .png.dds */
        size_t flen = strlen(fname);
        if (flen > 12u && flen < 48u && !strchr(fname, '/') && !strchr(fname, '\\') &&
            ascii_strcasecmp_local(fname + flen - 8u, ".png.dds") == 0) {
            char low[64];
            for (size_t i = 0; i < flen && i + 1 < sizeof(low); ++i) {
                char c = fname[i];
                low[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
            }
            low[flen] = '\0';
            if (is_ps3_prefix && flen >= 4u) {
                /* Map ps3_<name>.png.dds -> 360_<name>.png.dds in active custom theme pack */
                low[0] = '3'; low[1] = '6'; low[2] = '0';
            }
            int n = snprintf(out, out_cap, "%s/SKYRECOM/Recomp/Cache/btn_icons/%s/%s",
                             s_game_root, tdir, low);
            if (n <= 0 || (size_t)n >= out_cap) return 0;
#if defined(_WIN32)
            struct _stat64 st;
            if (_stat64(out, &st) != 0 || st.st_size < 128) return 0;
#else
            struct stat st;
            if (stat(out, &st) != 0 || st.st_size < 128) return 0;
#endif
            uint32_t lc = __atomic_fetch_add(&s_btn_icon_log_count, 1u, __ATOMIC_RELAXED);
            if (lc < 24u) {
                fprintf(stderr, "[VFS:BTN_ICON] theme=%s '%s' -> '%s' (%lld B)\n",
                        tdir, rel, out, (long long)st.st_size);
            }
            return 1;
        }
    }

    /* 3. Patched Vanilla/SkyUI menu SWFs (statsmenu.swf, lockpickingmenu.swf, startmenu.swf,
     *    tweenmenu.swf, bookmenu.swf, sleepwaitmenu.swf, dialoguemenu.swf, trainingmenu.swf,
     *    quest_journal.swf, plus inventory/magic/container/barter/gift/crafting/map when SkyUI
     *    is NOT active), AND patched loose mod SWFs (e.g. Scoped Bows' hudmenu.swf) served from
     *    Cache/btn_icons/<theme>/loose/<name>.swf ONLY while the real loose file exists on disk! */
    const char* swf_name = NULL;
    if (ascii_strncasecmp(rel, "Data/Interface/", 15) == 0) {
        swf_name = rel + 15;
    } else if (ascii_strncasecmp(rel, "Interface/", 10) == 0) {
        swf_name = rel + 10;
    }
    if (swf_name && swf_name[0] && !strchr(swf_name, '/') && !strchr(swf_name, '\\')) {
        size_t slen = strlen(swf_name);
        if (slen > 4u && slen < 48u && ascii_strcasecmp_local(swf_name + slen - 4u, ".swf") == 0) {
            char low[64];
            for (size_t i = 0; i < slen && i + 1 < sizeof(low); ++i) {
                char c = swf_name[i];
                low[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
            }
            low[slen] = '\0';

            /* Check whether a real loose mod .swf currently exists on disk in Data/Interface/ */
            int orig_exists = 0;
            if (ascii_strcasecmp_local(swf_name, "racesex_menu.swf") != 0) {
#if defined(_WIN32)
                struct _stat64 orig_st;
                if (_stat64(resolved, &orig_st) == 0 && !S_ISDIR(orig_st.st_mode)) orig_exists = 1;
#else
                struct stat orig_st;
                if (stat(resolved, &orig_st) == 0 && !S_ISDIR(orig_st.st_mode)) orig_exists = 1;
#endif
            }
            if (orig_exists) {
                /* Double-protected: ONLY serve loose/<low> while the real loose mod file exists on disk!
                 * If unpatched or missing in cache, return 0 to load the user's untouched loose mod SWF. */
                int ln = snprintf(out, out_cap, "%s/SKYRECOM/Recomp/Cache/btn_icons/%s/loose/%s",
                                  s_game_root, tdir, low);
                if (ln <= 0 || (size_t)ln >= out_cap) return 0;
#if defined(_WIN32)
                struct _stat64 lst;
                if (_stat64(out, &lst) != 0 || lst.st_size < 128) return 0;
#else
                struct stat lst;
                if (stat(out, &lst) != 0 || lst.st_size < 128) return 0;
#endif
                uint32_t lc = __atomic_fetch_add(&s_btn_icon_log_count, 1u, __ATOMIC_RELAXED);
                if (lc < 48u) {
                    fprintf(stderr, "[VFS:BTN_ICON] theme=%s (loose) '%s' -> '%s' (%lld B)\n",
                            tdir, rel, out, (long long)lst.st_size);
                }
                return 1;
            }
            int n = snprintf(out, out_cap, "%s/SKYRECOM/Recomp/Cache/btn_icons/%s/vanilla/%s",
                             s_game_root, tdir, low);
            if (n <= 0 || (size_t)n >= out_cap) return 0;
#if defined(_WIN32)
            struct _stat64 st;
            if (_stat64(out, &st) != 0 || st.st_size < 128) return 0;
#else
            struct stat st;
            if (stat(out, &st) != 0 || st.st_size < 128) return 0;
#endif
            uint32_t lc = __atomic_fetch_add(&s_btn_icon_log_count, 1u, __ATOMIC_RELAXED);
            if (lc < 48u) {
                fprintf(stderr, "[VFS:BTN_ICON] theme=%s '%s' -> '%s' (%lld B)\n",
                        tdir, rel, out, (long long)st.st_size);
            }
            return 1;
        }
    }
    return 0;
}

/* GetModuleFileName exposes TESV.exe while AOT is bound to the unpacked image. */
static int resolve_read_path_ex(const char* path, char* native, size_t capacity,
                                int* out_exists, int* out_is_dir) {
    int ex = -1, idir = -1;
    if (skyrecom_vfs_resolve_path_ex(path, native, capacity, &ex, &idir) != 0) {
        if (out_exists) *out_exists = 0;
        if (out_is_dir) *out_is_dir = 0;
        return -1;
    }
    size_t root_len = strlen(s_game_root);
    if (ascii_strncasecmp(native, s_game_root, root_len) == 0 &&
        ascii_strcasecmp_local(native + root_len, "/TESV.exe") == 0) {
        int n;
        if (s_exe_native_path[0]) {
            n = snprintf(native, capacity, "%s", s_exe_native_path);
        } else {
            n = snprintf(native, capacity, "%s/TESV.exe.unpacked.exe", s_game_root);
        }
        if (n < 0 || (size_t)n >= capacity) return -1;
        posix_ci_refine_ex(s_game_root, native, capacity, &ex, &idir);
        if (out_exists) *out_exists = ex;
        if (out_is_dir) *out_is_dir = idir;
        return 0;
    }
    {
        char icon_path[512];
        if (try_resolve_button_icon_override(native, icon_path, sizeof(icon_path))) {
            snprintf(native, capacity, "%s", icon_path);
            if (out_exists) *out_exists = 1;
            if (out_is_dir) *out_is_dir = 0;
            return 0;
        }
        if (ex != 1 && try_resolve_button_icon_dir(native, icon_path, sizeof(icon_path))) {
            snprintf(native, capacity, "%s", icon_path);
            if (out_exists) *out_exists = 1;
            if (out_is_dir) *out_is_dir = 1;
            return 0;
        }
    }
    if (ex != 1) {
        char fallback[512];
        if (try_resolve_localized_string_fallback(native, fallback, sizeof(fallback))) {
            snprintf(native, capacity, "%s", fallback);
            ex = 1;
            idir = 0;
        }
    }
    if (out_exists) *out_exists = ex;
    if (out_is_dir) *out_is_dir = idir;
    return 0;
}

HANDLE skyrecom_create_file_a(const char* lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                              void* lpSecurityAttributes, DWORD dwCreationDisposition,
                              DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
    (void)lpSecurityAttributes;
    (void)dwFlagsAndAttributes;
    (void)hTemplateFile;

    char resolved[512];
    int read_open = dwCreationDisposition == OPEN_EXISTING && !(dwDesiredAccess & (GENERIC_WRITE | GENERIC_ALL));
    int cached_exists = -1, cached_is_dir = -1;
    int result = read_open ? resolve_read_path_ex(lpFileName, resolved, sizeof(resolved), &cached_exists, &cached_is_dir)
                           : skyrecom_vfs_resolve_path(lpFileName, resolved, sizeof(resolved));
    if (result != 0) {
        skyrecom_set_last_error(3u /* ERROR_PATH_NOT_FOUND */);
        return INVALID_HANDLE_VALUE;
    }
    if (read_open && cached_exists == 0) {
        /* Confirmed absent in O(1) dir cache — skip FUSE fopen() completely! */
        skyrecom_set_last_error(2u /* ERROR_FILE_NOT_FOUND */);
        return INVALID_HANDLE_VALUE;
    }

    /* Fast path: small read-only loose file already in RAM LRU cache -> ZERO FUSE IPC! */
    int ro_eligible = read_open && vfs_ro_cache_is_eligible_path(resolved) &&
                      !(s_oneshot_load_save[0] != '\0' && is_skyrim_ini_path(resolved));
    if (ro_eligible) {
        vfs_lock();
        for (int ci = 0; ci < VFS_RO_CACHE_SLOTS; ++ci) {
            if (s_ro_cache[ci].used && strcmp(s_ro_cache[ci].path, resolved) == 0) {
                char* dup = (char*)malloc(s_ro_cache[ci].size);
                if (dup) {
                    memcpy(dup, s_ro_cache[ci].data, s_ro_cache[ci].size);
                    s_ro_cache[ci].lru_seq = ++s_ro_cache_seq;
                    HANDLE hit_h = INVALID_HANDLE_VALUE;
                    for (int i = 0; i < MAX_VFS_FILES; ++i) {
                        if (!s_files[i].in_use) {
                            s_files[i].in_use = 1;
                            s_files[i].fp = NULL;
                            s_files[i].fd = -1;
                            s_files[i].access = dwDesiredAccess;
                            s_files[i].share = dwShareMode;
                            s_files[i].write_dirty = 0u;
                            s_files[i].is_ini = 0u;
                            s_files[i].dds_virt = 0u;
                            s_files[i].dds_skip = 0;
                            s_files[i].dds_vpos = 0;
                            s_files[i].dds_vsize = 0;
                            s_files[i].cached_size = (int64_t)s_ro_cache[ci].size;
                            s_files[i].mem_buf = dup;
                            s_files[i].mem_size = s_ro_cache[ci].size;
                            s_files[i].mem_pos = 0u;
                            s_files[i].mem_ct = s_ro_cache[ci].ct;
                            s_files[i].mem_at = s_ro_cache[ci].at;
                            s_files[i].mem_wt = s_ro_cache[ci].wt;
                            strncpy(s_files[i].path, resolved, sizeof(s_files[i].path) - 1);
                            s_files[i].path[sizeof(s_files[i].path) - 1] = '\0';
                            hit_h = (HANDLE)(uintptr_t)(0x20000000u | (uint32_t)(i + 1));
                            break;
                        }
                    }
                    vfs_unlock();
                    if (hit_h != INVALID_HANDLE_VALUE) return hit_h;
                    free(dup);
                    skyrecom_set_last_error(4u);
                    return INVALID_HANDLE_VALUE;
                }
                break;
            }
        }
        vfs_unlock();
    }

    if (dwDesiredAccess & (GENERIC_WRITE | GENERIC_ALL)) {
        vfs_lock();
        vfs_ro_cache_invalidate_path_locked(resolved);
        vfs_unlock();
    }

    const char* mode = "rb";
    if ((dwDesiredAccess & GENERIC_WRITE) && (dwDesiredAccess & GENERIC_READ)) {
        if (dwCreationDisposition == CREATE_ALWAYS || dwCreationDisposition == TRUNCATE_EXISTING) {
            mode = "wb+";
        } else {
            mode = "rb+";
        }
    } else if (dwDesiredAccess & GENERIC_WRITE) {
        if (dwCreationDisposition == CREATE_ALWAYS || dwCreationDisposition == CREATE_NEW || dwCreationDisposition == TRUNCATE_EXISTING) {
            mode = "wb";
        } else {
            mode = "ab";
        }
    } else {
        /* Read-only */
        mode = "rb";
    }

    if (dwCreationDisposition == CREATE_NEW) {
        FILE* test_fp = fopen(resolved, "rb");
        if (test_fp) {
            fclose(test_fp);
            skyrecom_set_last_error(80u /* ERROR_FILE_EXISTS */);
            return INVALID_HANDLE_VALUE;
        }
    }

    if (dwDesiredAccess & GENERIC_WRITE) {
        ensure_parent_dirs(resolved);
    }

    FILE* fp = fopen(resolved, mode);
    if (!fp && (dwDesiredAccess & GENERIC_WRITE) &&
        (dwCreationDisposition == OPEN_ALWAYS || dwCreationDisposition == CREATE_NEW)) {
        fp = fopen(resolved, "wb+");
    }

    if (!fp) {
        skyrecom_set_last_error(2u /* ERROR_FILE_NOT_FOUND */);
        return INVALID_HANDLE_VALUE;
    }
    uint8_t path_is_ini = 0u;
    uint8_t path_is_dds = 0u;
    {
        size_t rlen = strlen(resolved);
        if (rlen >= 4u) {
            if (ascii_strcasecmp_local(resolved + rlen - 4u, ".ini") == 0) path_is_ini = 1u;
            else if (ascii_strcasecmp_local(resolved + rlen - 4u, ".dds") == 0) path_is_dds = 1u;
        }
    }

    int raw_fd;
#if defined(_WIN32)
    raw_fd = _fileno(fp);
#else
    raw_fd = fileno(fp);
#endif
    int64_t pre_size = -1;
    uint64_t pre_ct = 0u, pre_at = 0u, pre_wt = 0u;
    uint8_t dds_virt_active = 0u;
    uint8_t dds_hdr_tmp[128];
    int64_t dds_skip_tmp = 0;
    int64_t dds_vsize_tmp = 0;

    if ((dwDesiredAccess & GENERIC_WRITE) == 0u && raw_fd >= 0) {
#if defined(_WIN32)
        struct _stat64 st;
        if (_fstat64(raw_fd, &st) == 0) {
            pre_size = (int64_t)st.st_size;
            pre_ct = unix_sec_to_filetime(st.st_ctime);
            pre_at = unix_sec_to_filetime(st.st_atime);
            pre_wt = unix_sec_to_filetime(st.st_mtime);
        }
#else
        struct stat st;
        if (fstat(raw_fd, &st) == 0) {
            pre_size = (int64_t)st.st_size;
            pre_ct = unix_sec_to_filetime(st.st_ctime);
            pre_at = unix_sec_to_filetime(st.st_atime);
            pre_wt = unix_sec_to_filetime(st.st_mtime);
        }
#endif
        if (ro_eligible && !path_is_dds && pre_size > 0 && (size_t)pre_size <= VFS_RO_CACHE_MAX_FILE) {
            size_t fsz = (size_t)pre_size;
            uint8_t* mb = (uint8_t*)malloc(fsz);
            if (mb) {
                size_t got = fread(mb, 1, fsz, fp);
                if (got == fsz) {
                    fclose(fp);
                    vfs_lock();
                    vfs_ro_cache_put_locked(resolved, mb, fsz, pre_ct, pre_at, pre_wt);
                    HANDLE c_h = INVALID_HANDLE_VALUE;
                    for (int i = 0; i < MAX_VFS_FILES; ++i) {
                        if (!s_files[i].in_use) {
                            s_files[i].in_use = 1;
                            s_files[i].fp = NULL;
                            s_files[i].fd = -1;
                            s_files[i].access = dwDesiredAccess;
                            s_files[i].share = dwShareMode;
                            s_files[i].write_dirty = 0u;
                            s_files[i].is_ini = path_is_ini;
                            s_files[i].dds_virt = 0u;
                            s_files[i].dds_skip = 0;
                            s_files[i].dds_vpos = 0;
                            s_files[i].dds_vsize = 0;
                            s_files[i].cached_size = pre_size;
                            s_files[i].mem_buf = (char*)mb;
                            s_files[i].mem_size = fsz;
                            s_files[i].mem_pos = 0u;
                            s_files[i].mem_ct = pre_ct;
                            s_files[i].mem_at = pre_at;
                            s_files[i].mem_wt = pre_wt;
                            strncpy(s_files[i].path, resolved, sizeof(s_files[i].path) - 1);
                            s_files[i].path[sizeof(s_files[i].path) - 1] = '\0';
                            c_h = (HANDLE)(uintptr_t)(0x20000000u | (uint32_t)(i + 1));
                            break;
                        }
                    }
                    vfs_unlock();
                    if (c_h != INVALID_HANDLE_VALUE) return c_h;
                    free(mb);
                    skyrecom_set_last_error(4u);
                    return INVALID_HANDLE_VALUE;
                }
                free(mb);
                rewind(fp);
            }
        }
        if (read_open && path_is_dds && pre_size > 262144) {
            uint32_t max_dim = __atomic_load_n(&s_vfs_dds_max_dim, __ATOMIC_ACQUIRE);
            if (max_dim > 0u && vfs_try_prepare_dds_mipskip(raw_fd, fp, pre_size, max_dim,
                                                            dds_hdr_tmp, &dds_skip_tmp,
                                                            &dds_vsize_tmp, resolved)) {
                dds_virt_active = 1u;
            }
        }
    }

    /* Android FUSE I/O optimization: default bionic stdio buffer is only 4 KiB, causing
     * thousands of /dev/fuse IPC round-trips during QuickSave / QuickLoad (.ess/.skse).
     * Use 256 KiB stdio buffering for saves/writes/archives and 64 KiB for general files.
     * Skip stdio buffer allocation for virtual DDS mip-skip handles (they read via pread). */
    if (!dds_virt_active) {
        size_t rlen = strlen(resolved);
        int is_large_or_save = ((dwDesiredAccess & GENERIC_WRITE) != 0u) ||
            (rlen >= 4u && (
                ascii_strcasecmp_local(resolved + rlen - 4u, ".ess") == 0 ||
                ascii_strcasecmp_local(resolved + rlen - 4u, ".tmp") == 0 ||
                ascii_strcasecmp_local(resolved + rlen - 4u, ".bak") == 0 ||
                ascii_strcasecmp_local(resolved + rlen - 4u, ".bsa") == 0 ||
                ascii_strcasecmp_local(resolved + rlen - 4u, ".esm") == 0 ||
                ascii_strcasecmp_local(resolved + rlen - 4u, ".esp") == 0
            )) ||
            (rlen >= 5u && ascii_strcasecmp_local(resolved + rlen - 5u, ".skse") == 0);
        setvbuf(fp, NULL, _IOFBF, is_large_or_save ? (256u * 1024u) : (64u * 1024u));
    }
    if (dwDesiredAccess & (GENERIC_WRITE | GENERIC_ALL)) {
        vfs_dir_cache_invalidate_parent(resolved);
    }

    vfs_lock();
    HANDLE ret_handle = INVALID_HANDLE_VALUE;
    for (int i = 0; i < MAX_VFS_FILES; ++i) {
        if (!s_files[i].in_use) {
            s_files[i].in_use = 1;
            s_files[i].fp = fp;
            s_files[i].fd = raw_fd;
            s_files[i].access = dwDesiredAccess;
            s_files[i].share = dwShareMode;
            s_files[i].write_dirty = 0u;
            s_files[i].is_ini = path_is_ini;
            s_files[i].dds_virt = dds_virt_active;
            s_files[i].dds_skip = dds_skip_tmp;
            s_files[i].dds_vpos = 0;
            s_files[i].dds_vsize = dds_vsize_tmp;
            if (dds_virt_active) {
                memcpy(s_files[i].dds_hdr, dds_hdr_tmp, 128u);
            }
            s_files[i].cached_size = dds_virt_active ? dds_vsize_tmp : pre_size;
            s_files[i].mem_buf = NULL;
            s_files[i].mem_size = 0;
            s_files[i].mem_pos = 0;
            if (read_open && s_oneshot_load_save[0] != '\0' && is_skyrim_ini_path(resolved)) {
                size_t mb_len = 0;
                char* mb = build_oneshot_skyrim_ini_buffer(fp, s_oneshot_load_save, &mb_len);
                if (mb) {
                    s_files[i].mem_buf = mb;
                    s_files[i].mem_size = mb_len;
                    s_files[i].mem_pos = 0;
                    s_files[i].cached_size = (int64_t)mb_len;
                    fprintf(stderr, "[VFS:ONESHOT] Injected sStartingConsoleCommand=load \"%s\" into Skyrim.ini stream (in-memory only)\n",
                            s_oneshot_load_save);
                    s_oneshot_load_save[0] = '\0';
                }
            }
            strncpy(s_files[i].path, resolved, sizeof(s_files[i].path) - 1);
            s_files[i].path[sizeof(s_files[i].path) - 1] = '\0';
            ret_handle = (HANDLE)(uintptr_t)(0x20000000u | (uint32_t)(i + 1));
            break;
        }
    }
    vfs_unlock();

    if (ret_handle == INVALID_HANDLE_VALUE) {
        fclose(fp);
        skyrecom_set_last_error(4u /* ERROR_TOO_MANY_OPEN_FILES */);
    }
    return ret_handle;
}

static int vfs_handle_to_index(HANDLE h) {
    uint32_t raw = (uint32_t)(uintptr_t)h;
    if ((raw & 0xFF000000u) != 0x20000000u) return -1;
    uint32_t idx = (raw & 0x00FFFFFFu) - 1u;
    if (idx >= MAX_VFS_FILES) return -1;
    return (int)idx;
}

static int vfs_find_handle_to_index(HANDLE h) {
    uint32_t raw = (uint32_t)(uintptr_t)h;
    if ((raw & 0xFF000000u) != 0x21000000u) return -1;
    uint32_t idx = (raw & 0x00FFFFFFu) - 1u;
    if (idx >= MAX_VFS_FINDERS) return -1;
    return (int)idx;
}

BOOL skyrecom_read_file(HANDLE hFile, LPVOID lpBuffer, DWORD nNumberOfBytesToRead,
                        DWORD* lpNumberOfBytesRead, void* lpOverlapped) {
    (void)lpOverlapped;
    int idx = vfs_handle_to_index(hFile);
    if (idx < 0 || !s_files[idx].in_use || (!s_files[idx].fp && !s_files[idx].mem_buf)) {
        skyrecom_set_last_error(6u);
        return FALSE;
    }

    if (s_files[idx].mem_buf) {
        size_t avail = (s_files[idx].mem_pos < s_files[idx].mem_size)
                     ? (s_files[idx].mem_size - s_files[idx].mem_pos) : 0u;
        size_t take = (nNumberOfBytesToRead < avail) ? (size_t)nNumberOfBytesToRead : avail;
        if (take > 0u) {
            memcpy(lpBuffer, s_files[idx].mem_buf + s_files[idx].mem_pos, take);
            s_files[idx].mem_pos += take;
        }
        if (lpNumberOfBytesRead) *lpNumberOfBytesRead = (DWORD)take;
        return TRUE;
    }

    if (s_files[idx].dds_virt) {
        DWORD got = 0u;
        BOOL ok = vfs_read_dds_virt(&s_files[idx], s_files[idx].dds_vpos, lpBuffer, nNumberOfBytesToRead, &got);
        s_files[idx].dds_vpos += (int64_t)got;
        if (lpNumberOfBytesRead) *lpNumberOfBytesRead = got;
        return ok;
    }

    if (s_files[idx].write_dirty) {
        fflush(s_files[idx].fp);
        s_files[idx].write_dirty = 0u;
    }
    size_t read_bytes = fread(lpBuffer, 1, nNumberOfBytesToRead, s_files[idx].fp);
    __atomic_fetch_add(&s_vfs_read_calls, 1u, __ATOMIC_RELAXED);
    if (read_bytes > 0u) {
        __atomic_fetch_add(&s_vfs_read_bytes, (uint64_t)read_bytes, __ATOMIC_RELAXED);
    }
    if (lpNumberOfBytesRead) *lpNumberOfBytesRead = (DWORD)read_bytes;
    return TRUE;
}

BOOL skyrecom_write_file(HANDLE hFile, LPCVOID lpBuffer, DWORD nNumberOfBytesToWrite,
                         DWORD* lpNumberOfBytesWritten, void* lpOverlapped) {
    (void)lpOverlapped;
    int idx = vfs_handle_to_index(hFile);
    if (idx < 0 || !s_files[idx].in_use || !s_files[idx].fp) {
        skyrecom_set_last_error(6u);
        return FALSE;
    }

    /* Buffered write: do NOT call fflush() per WriteFile! Skyrim writes .ess saves in tens of
     * thousands of small chunks; per-call fflush() caused 50,000+ Android FUSE IPC stalls.
     * Data is flushed automatically when the 256 KiB stdio buffer fills, on seek/read/stat/flush/close. */
    size_t written = fwrite(lpBuffer, 1, nNumberOfBytesToWrite, s_files[idx].fp);
    s_files[idx].write_dirty = 1u;
    s_files[idx].cached_size = -1;
    if (s_files[idx].is_ini) {
        vfs_lock();
        ini_cache_invalidate_all_locked();
        vfs_unlock();
    }
    if (lpNumberOfBytesWritten) *lpNumberOfBytesWritten = (DWORD)written;
    return (written == nNumberOfBytesToWrite);
}

BOOL skyrecom_read_file_at(HANDLE hFile, uint64_t offset, LPVOID lpBuffer, DWORD nNumberOfBytesToRead,
                           DWORD* lpNumberOfBytesRead) {
    if (lpNumberOfBytesRead) *lpNumberOfBytesRead = 0u;
    int idx = vfs_handle_to_index(hFile);
    if (idx < 0 || !s_files[idx].in_use || (!s_files[idx].fp && !s_files[idx].mem_buf)) {
        skyrecom_set_last_error(6u);
        return FALSE;
    }
    if (nNumberOfBytesToRead == 0u) return TRUE;
    if (!lpBuffer) {
        skyrecom_set_last_error(87u);
        return FALSE;
    }
    if (s_files[idx].mem_buf) {
        size_t avail = (offset < (uint64_t)s_files[idx].mem_size)
                     ? (s_files[idx].mem_size - (size_t)offset) : 0u;
        size_t take = (nNumberOfBytesToRead < avail) ? (size_t)nNumberOfBytesToRead : avail;
        if (take > 0u) memcpy(lpBuffer, s_files[idx].mem_buf + (size_t)offset, take);
        if (lpNumberOfBytesRead) *lpNumberOfBytesRead = (DWORD)take;
        return TRUE;
    }
    if (s_files[idx].dds_virt) {
        return vfs_read_dds_virt(&s_files[idx], (int64_t)offset, lpBuffer, nNumberOfBytesToRead, lpNumberOfBytesRead);
    }
#if defined(_WIN32)
    vfs_lock();
    FILE* fp = s_files[idx].fp;
    int64_t saved = _ftelli64(fp);
    if (_fseeki64(fp, (int64_t)offset, SEEK_SET) != 0) {
        vfs_unlock();
        skyrecom_set_last_error(131u);
        return FALSE;
    }
    size_t got = fread(lpBuffer, 1, nNumberOfBytesToRead, fp);
    if (saved >= 0) _fseeki64(fp, saved, SEEK_SET);
    vfs_unlock();
    __atomic_fetch_add(&s_vfs_read_calls, 1u, __ATOMIC_RELAXED);
    if (got > 0u) __atomic_fetch_add(&s_vfs_read_bytes, (uint64_t)got, __ATOMIC_RELAXED);
    if (lpNumberOfBytesRead) *lpNumberOfBytesRead = (DWORD)got;
    return TRUE;
#else
    if (s_files[idx].write_dirty) {
        fflush(s_files[idx].fp);
        s_files[idx].write_dirty = 0u;
    }
    int fd = s_files[idx].fd;
    if (fd < 0) {
        skyrecom_set_last_error(6u);
        return FALSE;
    }
    uint8_t* dst = (uint8_t*)lpBuffer;
    size_t total = 0u;
    while (total < (size_t)nNumberOfBytesToRead) {
        ssize_t r = pread(fd, dst + total, (size_t)nNumberOfBytesToRead - total, (off_t)(offset + total));
        if (r < 0) {
            if (errno == EINTR) continue;
            skyrecom_set_last_error(30u /* ERROR_READ_FAULT */);
            if (lpNumberOfBytesRead) *lpNumberOfBytesRead = (DWORD)total;
            return FALSE;
        }
        if (r == 0) break; /* EOF */
        total += (size_t)r;
    }
    __atomic_fetch_add(&s_vfs_read_calls, 1u, __ATOMIC_RELAXED);
    if (total > 0u) __atomic_fetch_add(&s_vfs_read_bytes, (uint64_t)total, __ATOMIC_RELAXED);
    if (lpNumberOfBytesRead) *lpNumberOfBytesRead = (DWORD)total;
    return TRUE;
#endif
}

BOOL skyrecom_write_file_at(HANDLE hFile, uint64_t offset, LPCVOID lpBuffer, DWORD nNumberOfBytesToWrite,
                            DWORD* lpNumberOfBytesWritten) {
    if (lpNumberOfBytesWritten) *lpNumberOfBytesWritten = 0u;
    int idx = vfs_handle_to_index(hFile);
    if (idx < 0 || !s_files[idx].in_use || !s_files[idx].fp) {
        skyrecom_set_last_error(6u);
        return FALSE;
    }
    if (nNumberOfBytesToWrite == 0u) return TRUE;
    if (!lpBuffer) {
        skyrecom_set_last_error(87u);
        return FALSE;
    }
#if defined(_WIN32)
    vfs_lock();
    FILE* fp = s_files[idx].fp;
    int64_t saved = _ftelli64(fp);
    if (_fseeki64(fp, (int64_t)offset, SEEK_SET) != 0) {
        vfs_unlock();
        skyrecom_set_last_error(131u);
        return FALSE;
    }
    size_t put = fwrite(lpBuffer, 1, nNumberOfBytesToWrite, fp);
    fflush(fp);
    if (saved >= 0) _fseeki64(fp, saved, SEEK_SET);
    ini_cache_invalidate_all_locked();
    vfs_unlock();
    if (lpNumberOfBytesWritten) *lpNumberOfBytesWritten = (DWORD)put;
    return (put == nNumberOfBytesToWrite);
#else
    if (s_files[idx].write_dirty) {
        fflush(s_files[idx].fp);
        s_files[idx].write_dirty = 0u;
    }
    int fd = s_files[idx].fd;
    if (fd < 0) {
        skyrecom_set_last_error(6u);
        return FALSE;
    }
    const uint8_t* src = (const uint8_t*)lpBuffer;
    size_t total = 0u;
    while (total < (size_t)nNumberOfBytesToWrite) {
        ssize_t w = pwrite(fd, src + total, (size_t)nNumberOfBytesToWrite - total, (off_t)(offset + total));
        if (w < 0) {
            if (errno == EINTR) continue;
            skyrecom_set_last_error(29u /* ERROR_WRITE_FAULT */);
            if (lpNumberOfBytesWritten) *lpNumberOfBytesWritten = (DWORD)total;
            return FALSE;
        }
        total += (size_t)w;
    }
    s_files[idx].cached_size = -1;
    if (s_files[idx].is_ini) {
        vfs_lock();
        ini_cache_invalidate_all_locked();
        vfs_unlock();
    }
    if (lpNumberOfBytesWritten) *lpNumberOfBytesWritten = (DWORD)total;
    return (total == nNumberOfBytesToWrite);
#endif
}

DWORD skyrecom_set_file_pointer(HANDLE hFile, LONG lDistanceToMove, LONG* lpDistanceToMoveHigh, DWORD dwMoveMethod) {
    int idx = vfs_handle_to_index(hFile);
    if (idx < 0 || !s_files[idx].in_use || (!s_files[idx].fp && !s_files[idx].mem_buf)) {
        skyrecom_set_last_error(6u);
        return INVALID_FILE_SIZE;
    }

    int origin = SEEK_SET;
    if (dwMoveMethod == FILE_CURRENT) origin = SEEK_CUR;
    else if (dwMoveMethod == FILE_END) origin = SEEK_END;

    int64_t offset = (int64_t)lDistanceToMove;
    if (lpDistanceToMoveHigh) {
        offset = ((int64_t)(*lpDistanceToMoveHigh) << 32) | (uint32_t)lDistanceToMove;
    }

    if (s_files[idx].mem_buf) {
        int64_t base = 0;
        if (origin == SEEK_CUR) base = (int64_t)s_files[idx].mem_pos;
        else if (origin == SEEK_END) base = (int64_t)s_files[idx].mem_size;
        int64_t np = base + offset;
        if (np < 0) return INVALID_FILE_SIZE;
        if ((size_t)np > s_files[idx].mem_size) np = (int64_t)s_files[idx].mem_size;
        s_files[idx].mem_pos = (size_t)np;
        if (lpDistanceToMoveHigh) *lpDistanceToMoveHigh = (LONG)(np >> 32);
        return (DWORD)((uint64_t)np & 0xFFFFFFFFu);
    }

    if (s_files[idx].dds_virt) {
        int64_t base = 0;
        if (origin == SEEK_CUR) base = s_files[idx].dds_vpos;
        else if (origin == SEEK_END) base = s_files[idx].dds_vsize;
        int64_t np = base + offset;
        if (np < 0) return INVALID_FILE_SIZE;
        if (np > s_files[idx].dds_vsize) np = s_files[idx].dds_vsize;
        s_files[idx].dds_vpos = np;
        if (lpDistanceToMoveHigh) *lpDistanceToMoveHigh = (LONG)(np >> 32);
        return (DWORD)((uint64_t)np & 0xFFFFFFFFu);
    }

#if defined(_WIN32)
    if (_fseeki64(s_files[idx].fp, offset, origin) != 0) return INVALID_FILE_SIZE;
    s_files[idx].write_dirty = 0u;
    int64_t new_pos = _ftelli64(s_files[idx].fp);
#else
    if (fseeko(s_files[idx].fp, (off_t)offset, origin) != 0) return INVALID_FILE_SIZE;
    s_files[idx].write_dirty = 0u;
    off_t new_pos = ftello(s_files[idx].fp);
#endif
    if (new_pos < 0) return INVALID_FILE_SIZE;

    if (lpDistanceToMoveHigh) {
        *lpDistanceToMoveHigh = (LONG)(new_pos >> 32);
    }
    return (DWORD)((uint64_t)new_pos & 0xFFFFFFFFu);
}

DWORD skyrecom_get_file_size(HANDLE hFile, DWORD* lpFileSizeHigh) {
    int64_t sz = 0;
    if (!skyrecom_get_file_size_ex(hFile, &sz)) return INVALID_FILE_SIZE;
    if (lpFileSizeHigh) {
        *lpFileSizeHigh = (DWORD)((uint64_t)sz >> 32);
    }
    return (DWORD)((uint64_t)sz & 0xFFFFFFFFu);
}

BOOL skyrecom_get_file_size_ex(HANDLE hFile, int64_t* lpFileSize) {
    int idx = vfs_handle_to_index(hFile);
    if (idx < 0 || !s_files[idx].in_use || (!s_files[idx].fp && !s_files[idx].mem_buf) || !lpFileSize) {
        skyrecom_set_last_error(6u);
        return FALSE;
    }
    if (s_files[idx].cached_size >= 0) {
        *lpFileSize = s_files[idx].cached_size;
        return TRUE;
    }
    if (s_files[idx].write_dirty) {
        fflush(s_files[idx].fp);
        s_files[idx].write_dirty = 0u;
    }
#if defined(_WIN32)
    struct _stat64 st;
    if (_fstat64(s_files[idx].fd, &st) != 0) return FALSE;
    *lpFileSize = (int64_t)st.st_size;
#else
    struct stat st;
    if (fstat(s_files[idx].fd, &st) != 0) return FALSE;
    *lpFileSize = (int64_t)st.st_size;
#endif
    return TRUE;
}

BOOL skyrecom_get_file_time(HANDLE hFile, uint64_t* lpCreation, uint64_t* lpLastAccess, uint64_t* lpLastWrite) {
    int idx = vfs_handle_to_index(hFile);
    if (idx < 0 || !s_files[idx].in_use || (!s_files[idx].fp && !s_files[idx].mem_buf)) {
        skyrecom_set_last_error(6u);
        return FALSE;
    }
    if (!s_files[idx].fp && s_files[idx].mem_buf) {
        if (lpCreation)   *lpCreation   = s_files[idx].mem_ct;
        if (lpLastAccess) *lpLastAccess = s_files[idx].mem_at;
        if (lpLastWrite)  *lpLastWrite  = s_files[idx].mem_wt;
        return TRUE;
    }
#if defined(_WIN32)
    struct _stat64 st;
    if (_fstat64(s_files[idx].fd, &st) != 0) return FALSE;
#else
    struct stat st;
    if (fstat(s_files[idx].fd, &st) != 0) return FALSE;
#endif
    if (lpCreation)   *lpCreation   = unix_sec_to_filetime(st.st_ctime);
    if (lpLastAccess) *lpLastAccess = unix_sec_to_filetime(st.st_atime);
    if (lpLastWrite)  *lpLastWrite  = unix_sec_to_filetime(st.st_mtime);
    return TRUE;
}

BOOL skyrecom_flush_file_buffers(HANDLE hFile) {
    int idx = vfs_handle_to_index(hFile);
    if (idx < 0 || !s_files[idx].in_use || (!s_files[idx].fp && !s_files[idx].mem_buf)) return FALSE;
    if (!s_files[idx].fp) return TRUE;
    s_files[idx].write_dirty = 0u;
    return fflush(s_files[idx].fp) == 0 ? TRUE : FALSE;
}

BOOL skyrecom_set_end_of_file(HANDLE hFile) {
    int idx = vfs_handle_to_index(hFile);
    if (idx < 0 || !s_files[idx].in_use || !s_files[idx].fp) return FALSE;
    fflush(s_files[idx].fp);
    s_files[idx].write_dirty = 0u;
#if defined(_WIN32)
    int64_t pos = _ftelli64(s_files[idx].fp);
    return (pos >= 0 && _chsize_s(s_files[idx].fd, pos) == 0) ? TRUE : FALSE;
#else
    off_t pos = ftello(s_files[idx].fp);
    return (pos >= 0 && ftruncate(s_files[idx].fd, pos) == 0) ? TRUE : FALSE;
#endif
}

BOOL skyrecom_close_handle(HANDLE hObject) {
    int idx = vfs_handle_to_index(hObject);
    if (idx < 0) return FALSE;

    vfs_lock();
    if (s_files[idx].in_use) {
        if (s_files[idx].fp) {
            fclose(s_files[idx].fp);
            s_files[idx].fp = NULL;
        }
        if (s_files[idx].mem_buf) {
            free(s_files[idx].mem_buf);
            s_files[idx].mem_buf = NULL;
            s_files[idx].mem_size = 0;
            s_files[idx].mem_pos = 0;
        }
        s_files[idx].dds_virt = 0u;
        s_files[idx].dds_skip = 0;
        s_files[idx].dds_vpos = 0;
        s_files[idx].dds_vsize = 0;
        s_files[idx].in_use = 0;
        vfs_unlock();
        return TRUE;
    }
    vfs_unlock();
    return FALSE;
}

DWORD skyrecom_get_file_attributes_a(const char* lpFileName) {
    char resolved[512];
    int cached_exists = -1, cached_is_dir = -1;
    if (resolve_read_path_ex(lpFileName, resolved, sizeof(resolved), &cached_exists, &cached_is_dir) != 0) {
        return INVALID_FILE_ATTRIBUTES;
    }
    if (cached_exists == 0) {
        skyrecom_set_last_error(2u);
        return INVALID_FILE_ATTRIBUTES;
    }
    if (cached_exists == 1 && cached_is_dir >= 0) {
        return cached_is_dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
    }

#if defined(_WIN32)
    struct _stat64 st;
    if (_stat64(resolved, &st) != 0) {
        skyrecom_set_last_error(2u);
        return INVALID_FILE_ATTRIBUTES;
    }
#else
    struct stat st;
    if (stat(resolved, &st) != 0) {
        skyrecom_set_last_error(2u);
        return INVALID_FILE_ATTRIBUTES;
    }
#endif

    DWORD attr = FILE_ATTRIBUTE_ARCHIVE;
    if (S_ISDIR(st.st_mode)) {
        attr = FILE_ATTRIBUTE_DIRECTORY;
    }
    return attr;
}

BOOL skyrecom_get_file_attributes_ex_a(const char* lpFileName, SKYRECOM_FILE_ATTR_DATA* out_data) {
    if (!out_data) return FALSE;
    char resolved[512];
    int cached_exists = -1, cached_is_dir = -1;
    if (resolve_read_path_ex(lpFileName, resolved, sizeof(resolved), &cached_exists, &cached_is_dir) != 0) return FALSE;
    if (cached_exists == 0) {
        skyrecom_set_last_error(2u);
        return FALSE;
    }
#if !defined(_WIN32)
    if (cached_exists == 1) {
        int is_d = 0;
        uint64_t sz = 0u;
        time_t ctm = 0, atm = 0, mtm = 0;
        if (dir_cache_get_entry_stat(resolved, &is_d, &sz, &ctm, &atm, &mtm)) {
            memset(out_data, 0, sizeof(*out_data));
            out_data->dwFileAttributes = is_d ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
            uint64_t ct = unix_sec_to_filetime(ctm);
            uint64_t at = unix_sec_to_filetime(atm);
            uint64_t wt = unix_sec_to_filetime(mtm);
            out_data->ftCreationTimeLow    = (uint32_t)ct;
            out_data->ftCreationTimeHigh   = (uint32_t)(ct >> 32);
            out_data->ftLastAccessTimeLow  = (uint32_t)at;
            out_data->ftLastAccessTimeHigh = (uint32_t)(at >> 32);
            out_data->ftLastWriteTimeLow   = (uint32_t)wt;
            out_data->ftLastWriteTimeHigh  = (uint32_t)(wt >> 32);
            out_data->nFileSizeLow  = (uint32_t)sz;
            out_data->nFileSizeHigh = (uint32_t)(sz >> 32);
            return TRUE;
        }
    }
#endif
#if defined(_WIN32)
    struct _stat64 st;
    if (_stat64(resolved, &st) != 0) {
        skyrecom_set_last_error(2u);
        return FALSE;
    }
#else
    struct stat st;
    if (stat(resolved, &st) != 0) {
        skyrecom_set_last_error(2u);
        return FALSE;
    }
#endif
    memset(out_data, 0, sizeof(*out_data));
    out_data->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
    uint64_t ct = unix_sec_to_filetime(st.st_ctime);
    uint64_t at = unix_sec_to_filetime(st.st_atime);
    uint64_t wt = unix_sec_to_filetime(st.st_mtime);
    out_data->ftCreationTimeLow    = (uint32_t)ct;
    out_data->ftCreationTimeHigh   = (uint32_t)(ct >> 32);
    out_data->ftLastAccessTimeLow  = (uint32_t)at;
    out_data->ftLastAccessTimeHigh = (uint32_t)(at >> 32);
    out_data->ftLastWriteTimeLow   = (uint32_t)wt;
    out_data->ftLastWriteTimeHigh  = (uint32_t)(wt >> 32);
    uint64_t sz = (uint64_t)st.st_size;
    out_data->nFileSizeLow  = (uint32_t)sz;
    out_data->nFileSizeHigh = (uint32_t)(sz >> 32);
    return TRUE;
}

BOOL skyrecom_create_directory_a(const char* lpPathName) {
    char resolved[512];
    if (skyrecom_vfs_resolve_path(lpPathName, resolved, sizeof(resolved)) != 0) return FALSE;
    ensure_parent_dirs(resolved);
#if defined(_WIN32)
    if (_mkdir(resolved) == 0) return TRUE;
    if (GetFileAttributesA(resolved) != INVALID_FILE_ATTRIBUTES) {
        skyrecom_set_last_error(183u /* ERROR_ALREADY_EXISTS */);
        return FALSE;
    }
    return FALSE;
#else
    if (mkdir(resolved, 0755) == 0) {
        vfs_dir_cache_invalidate_parent(resolved);
        vfs_dir_cache_invalidate_dir(resolved);
        return TRUE;
    }
    if (errno == EEXIST) skyrecom_set_last_error(183u);
    return FALSE;
#endif
}

BOOL skyrecom_delete_file_a(const char* lpFileName) {
    char resolved[512];
    if (skyrecom_vfs_resolve_path(lpFileName, resolved, sizeof(resolved)) != 0) return FALSE;
    if (remove(resolved) == 0) {
        vfs_dir_cache_invalidate_parent(resolved);
        vfs_lock();
        ini_cache_invalidate_all_locked();
        vfs_ro_cache_invalidate_path_locked(resolved);
        vfs_unlock();
        return TRUE;
    }
    skyrecom_set_last_error(2u);
    return FALSE;
}

BOOL skyrecom_copy_file_a(const char* lpExisting, const char* lpNew, BOOL bFailIfExists) {
    char src[512], dst[512];
    if (skyrecom_vfs_resolve_path(lpExisting, src, sizeof(src)) != 0) return FALSE;
    if (skyrecom_vfs_resolve_path(lpNew, dst, sizeof(dst)) != 0) return FALSE;
    if (bFailIfExists) {
        FILE* chk = fopen(dst, "rb");
        if (chk) { fclose(chk); skyrecom_set_last_error(80u); return FALSE; }
    }
    ensure_parent_dirs(dst);
    FILE* fs = fopen(src, "rb");
    if (!fs) { skyrecom_set_last_error(2u); return FALSE; }
    FILE* fd = fopen(dst, "wb");
    if (!fd) { fclose(fs); return FALSE; }
    uint8_t stack_buf[16384];
    size_t copy_sz = 262144u;
    uint8_t* copy_buf = (uint8_t*)malloc(copy_sz);
    if (!copy_buf) { copy_buf = stack_buf; copy_sz = sizeof(stack_buf); }
    size_t n;
    while ((n = fread(copy_buf, 1, copy_sz, fs)) > 0) {
        fwrite(copy_buf, 1, n, fd);
    }
    if (copy_buf != stack_buf) free(copy_buf);
    fclose(fs);
    fclose(fd);
    vfs_dir_cache_invalidate_parent(dst);
    vfs_lock();
    ini_cache_invalidate_all_locked();
    vfs_ro_cache_invalidate_path_locked(dst);
    vfs_unlock();
    return TRUE;
}

BOOL skyrecom_move_file_a(const char* lpExisting, const char* lpNew) {
    char src[512], dst[512];
    if (skyrecom_vfs_resolve_path(lpExisting, src, sizeof(src)) != 0) return FALSE;
    if (skyrecom_vfs_resolve_path(lpNew, dst, sizeof(dst)) != 0) return FALSE;
    ensure_parent_dirs(dst);
    if (rename(src, dst) == 0) {
        vfs_dir_cache_invalidate_parent(src);
        vfs_dir_cache_invalidate_parent(dst);
        vfs_lock();
        ini_cache_invalidate_all_locked();
        vfs_ro_cache_invalidate_path_locked(src);
        vfs_ro_cache_invalidate_path_locked(dst);
        vfs_unlock();
        return TRUE;
    }
    return FALSE;
}

/* ============================================================================
 * Directory Enumeration (FindFirstFileA / FindNextFileA / FindClose)
 * ============================================================================ */
#if !defined(_WIN32)
static int wildmatch_ci(const char* pat, const char* str) {
    if (!pat || !*pat) return *str == '\0';
    if (strcmp(pat, "*.*") == 0 || strcmp(pat, "*") == 0) return 1;
    while (*pat) {
        if (*pat == '*') {
            while (*pat == '*') pat++;
            if (!*pat) return 1;
            while (*str) {
                if (wildmatch_ci(pat, str)) return 1;
                str++;
            }
            return 0;
        } else if (*pat == '?') {
            if (!*str) return 0;
            pat++; str++;
        } else {
            if (tolower((unsigned char)*pat) != tolower((unsigned char)*str)) return 0;
            pat++; str++;
        }
    }
    return *str == '\0';
}
#endif

static void fill_find_data_from_stat(SKYRECOM_WIN32_FIND_DATAA* out, const char* name,
                                      uint32_t attrs, uint64_t sz, uint64_t ct, uint64_t at, uint64_t wt) {
    memset(out, 0, sizeof(*out));
    out->dwFileAttributes     = attrs;
    out->ftCreationTimeLow    = (uint32_t)ct;
    out->ftCreationTimeHigh   = (uint32_t)(ct >> 32);
    out->ftLastAccessTimeLow  = (uint32_t)at;
    out->ftLastAccessTimeHigh = (uint32_t)(at >> 32);
    out->ftLastWriteTimeLow   = (uint32_t)wt;
    out->ftLastWriteTimeHigh  = (uint32_t)(wt >> 32);
    out->nFileSizeLow         = (uint32_t)sz;
    out->nFileSizeHigh        = (uint32_t)(sz >> 32);
    strncpy(out->cFileName, name, sizeof(out->cFileName) - 1);
    out->cFileName[sizeof(out->cFileName) - 1] = '\0';
}

static int str_contains_ci(const char* hay, const char* needle) {
    if (!hay || !needle || !*needle) return 0;
    size_t nlen = strlen(needle);
    for (const char* p = hay; *p; ++p) {
        if (ascii_strncasecmp(p, needle, nlen) == 0) return 1;
    }
    return 0;
}

HANDLE skyrecom_find_first_file_a(const char* lpFileName, SKYRECOM_WIN32_FIND_DATAA* out_data) {
    if (!lpFileName || !out_data) return INVALID_HANDLE_VALUE;
    int has_wild = (strpbrk(lpFileName, "*?") != NULL);
    char resolved[512];
    char dir_path[512];
    char pat[260];

#if defined(_WIN32)
    if (skyrecom_vfs_resolve_path(lpFileName, resolved, sizeof(resolved)) != 0) {
        skyrecom_set_last_error(3u);
        return INVALID_HANDLE_VALUE;
    }
    char icon_virtual_name[128] = {0};
    if (!has_wild) {
        char icon_path[512];
        if (try_resolve_button_icon_override(resolved, icon_path, sizeof(icon_path))) {
            const char* sl = strrchr(resolved, '/');
            if (!sl) sl = strrchr(resolved, '\\');
            snprintf(icon_virtual_name, sizeof(icon_virtual_name), "%s", sl ? (sl + 1) : resolved);
            snprintf(resolved, sizeof(resolved), "%s", icon_path);
        } else {
            char fallback[512];
            if (try_resolve_localized_string_fallback(resolved, fallback, sizeof(fallback))) {
                snprintf(resolved, sizeof(resolved), "%s", fallback);
            }
        }
    }
    if (__atomic_load_n(&s_oneshot_native_active, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&s_oneshot_saves_enumerated, __ATOMIC_ACQUIRE)) {
        if (str_contains_ci(resolved, "/saves/") || str_contains_ci(lpFileName, ".ess")) {
            __atomic_store_n(&s_oneshot_saves_enumerated, 1, __ATOMIC_RELEASE);
            fprintf(stderr, "[VFS:ONESHOT] MainMenu saves enumeration detected ('%s') — arming native BGSSaveLoadManager::Load\n",
                    lpFileName);
        }
    }
    WIN32_FIND_DATAA wfd;
    HANDLE hf = FindFirstFileA(resolved, &wfd);
    if (hf == INVALID_HANDLE_VALUE) {
        skyrecom_set_last_error((uint32_t)GetLastError());
        return INVALID_HANDLE_VALUE;
    }
    if (icon_virtual_name[0]) {
        strncpy(wfd.cFileName, icon_virtual_name, sizeof(wfd.cFileName) - 1);
        wfd.cFileName[sizeof(wfd.cFileName) - 1] = '\0';
    }
    vfs_lock();
    HANDLE ret = INVALID_HANDLE_VALUE;
    for (int i = 0; i < MAX_VFS_FINDERS; ++i) {
        if (!s_finders[i].in_use) {
            s_finders[i].in_use = 1;
            s_finders[i].hFind = hf;
            s_finders[i].has_first = 0;
            ret = (HANDLE)(uintptr_t)(0x21000000u | (uint32_t)(i + 1));
            break;
        }
    }
    vfs_unlock();
    if (ret == INVALID_HANDLE_VALUE) {
        FindClose(hf);
        return INVALID_HANDLE_VALUE;
    }
    memcpy(out_data, &wfd, sizeof(SKYRECOM_WIN32_FIND_DATAA));
    return ret;
#else
    /* Split wildcard pattern BEFORE resolving so '*.*' never enters posix_ci_refine(). */
    int dir_exists = -1;
    int virtual_icon_dir_kind = 0; /* 1=skyui, 2=exported */
    char virtual_icon_cache_dir[512] = {0};
    char virtual_exact_name[128] = {0};
    int inject_iface_subdirs = 0;
    int inject_large_fonts = 0;
    int inject_data_iface_dir = 0;
    if (has_wild) {
        char norm[512];
        strncpy(norm, lpFileName, sizeof(norm) - 1);
        norm[sizeof(norm) - 1] = '\0';
        normalize_slashes(norm);
        char* slash = strrchr(norm, '/');
        if (slash) {
            strncpy(pat, slash + 1, sizeof(pat) - 1);
            pat[sizeof(pat) - 1] = '\0';
            *slash = '\0';
            if (skyrecom_vfs_resolve_path_ex(norm[0] ? norm : ".", dir_path, sizeof(dir_path), &dir_exists, NULL) != 0) {
                skyrecom_set_last_error(3u);
                return INVALID_HANDLE_VALUE;
            }
        } else {
            strncpy(pat, norm, sizeof(pat) - 1);
            pat[sizeof(pat) - 1] = '\0';
            if (skyrecom_vfs_resolve_path_ex(".", dir_path, sizeof(dir_path), &dir_exists, NULL) != 0) {
                skyrecom_set_last_error(3u);
                return INVALID_HANDLE_VALUE;
            }
        }
        virtual_icon_dir_kind = try_resolve_button_icon_dir(dir_path, virtual_icon_cache_dir, sizeof(virtual_icon_cache_dir));
        if (virtual_icon_dir_kind != 0) {
            dir_exists = 1;
        } else if (is_data_interface_dir(dir_path)) {
            char probe_dir[512];
            snprintf(probe_dir, sizeof(probe_dir), "%s/skyui", dir_path);
            if (try_resolve_button_icon_dir(probe_dir, NULL, 0) != 0) {
                inject_iface_subdirs = 1;
            }
            if (__atomic_load_n(&s_large_fonts_enabled, __ATOMIC_ACQUIRE) && s_game_root[0]) {
                inject_large_fonts = 1;
                dir_exists = 1;
            }
        } else if (__atomic_load_n(&s_large_fonts_enabled, __ATOMIC_ACQUIRE) && s_game_root[0]) {
            size_t rlen = strlen(s_game_root);
            if (ascii_strncasecmp(dir_path, s_game_root, rlen) == 0) {
                const char* drel = dir_path + rlen;
                while (*drel == '/' || *drel == '\\') drel++;
                if (ascii_strcasecmp_local(drel, "Data") == 0) {
                    inject_data_iface_dir = 1;
                }
            }
        }
        snprintf(resolved, sizeof(resolved), "%s/%s", dir_path, pat);
    } else {
        int ex = -1;
        char orig_resolved[512] = {0};
        skyrecom_vfs_resolve_path_ex(lpFileName, orig_resolved, sizeof(orig_resolved), NULL, NULL);
        if (resolve_read_path_ex(lpFileName, resolved, sizeof(resolved), &ex, NULL) != 0) {
            skyrecom_set_last_error(3u);
            return INVALID_HANDLE_VALUE;
        }
        if (ex == 0) {
            skyrecom_set_last_error(2u);
            return INVALID_HANDLE_VALUE;
        }
        if (strcmp(orig_resolved, resolved) != 0) {
            const char* osl = strrchr(orig_resolved, '/');
            if (osl && osl[1]) {
                strncpy(virtual_exact_name, osl + 1, sizeof(virtual_exact_name) - 1);
                virtual_exact_name[sizeof(virtual_exact_name) - 1] = '\0';
            }
        }
        const char* slash = strrchr(resolved, '/');
        if (slash) {
            size_t dlen = (size_t)(slash - resolved);
            if (dlen == 0) strcpy(dir_path, "/");
            else {
                if (dlen >= sizeof(dir_path)) dlen = sizeof(dir_path) - 1;
                memcpy(dir_path, resolved, dlen);
                dir_path[dlen] = '\0';
            }
            strncpy(pat, slash + 1, sizeof(pat) - 1);
        } else {
            strcpy(dir_path, ".");
            strncpy(pat, resolved, sizeof(pat) - 1);
        }
        pat[sizeof(pat) - 1] = '\0';
    }

    /* Serve virtual button icon directories (Data/Interface/skyui/* and Data/Interface/exported/*)
     * merged cleanly WITH real on-disk mod files & subdirectories (e.g. Data/Interface/exported/widgets/
     * from Customizable UI Replacer / Widget Mod / AMOT) and NEVER shadowing loose mod menus! */
    if (virtual_icon_dir_kind != 0 && virtual_icon_cache_dir[0]) {
        size_t snap_cap = 64u;
        vfs_find_snap_entry_t* snap = (vfs_find_snap_entry_t*)malloc(snap_cap * sizeof(vfs_find_snap_entry_t));
        size_t snap_n = 0u;
        if (snap) {
            /* 1. Merge ALL real on-disk entries first (files AND subdirectories like exported/widgets/) */
            DIR* real_dp = opendir(dir_path);
            if (real_dp) {
                struct dirent* rde;
                while ((rde = readdir(real_dp)) != NULL) {
                    if (strcmp(rde->d_name, ".") == 0 || strcmp(rde->d_name, "..") == 0) continue;
                    if (!wildmatch_ci(pat, rde->d_name)) continue;
                    char rfp[512];
                    snprintf(rfp, sizeof(rfp), "%s/%s", dir_path, rde->d_name);
                    struct stat rst;
                    if (stat(rfp, &rst) != 0) continue;
                    if (snap_n >= snap_cap) {
                        size_t ncap = snap_cap * 2u;
                        vfs_find_snap_entry_t* ns = (vfs_find_snap_entry_t*)realloc(snap, ncap * sizeof(vfs_find_snap_entry_t));
                        if (!ns) break;
                        snap = ns;
                        snap_cap = ncap;
                    }
                    vfs_find_snap_entry_t* out_e = &snap[snap_n++];
                    strncpy(out_e->name, rde->d_name, sizeof(out_e->name) - 1);
                    out_e->name[sizeof(out_e->name) - 1] = '\0';
                    if (S_ISDIR(rst.st_mode)) {
                        out_e->attrs = FILE_ATTRIBUTE_DIRECTORY;
                        out_e->size  = 0u;
                        out_e->ct = out_e->at = out_e->wt = 0u;
                    } else {
                        out_e->attrs = FILE_ATTRIBUTE_ARCHIVE;
                        out_e->size  = (uint64_t)rst.st_size;
                        out_e->ct    = unix_sec_to_filetime(rst.st_ctime);
                        out_e->at    = unix_sec_to_filetime(rst.st_atime);
                        out_e->wt    = unix_sec_to_filetime(rst.st_mtime);
                    }
                }
                closedir(real_dp);
            }

            /* 2. Merge virtual button icon cache entries without duplicating real files or shadowing loose HUD mods */
            if (virtual_icon_dir_kind == 1) {
                char swf_path[512];
                snprintf(swf_path, sizeof(swf_path), "%s/skyui_buttonart.swf", virtual_icon_cache_dir);
                struct stat st;
                int dup = 0;
                for (size_t j = 0; j < snap_n; ++j) {
                    if (ascii_strcasecmp_local(snap[j].name, "buttonart.swf") == 0) { dup = 1; break; }
                }
                if (!dup && stat(swf_path, &st) == 0 && st.st_size >= 128 && wildmatch_ci(pat, "buttonart.swf")) {
                    if (snap_n >= snap_cap) {
                        size_t ncap = snap_cap * 2u;
                        vfs_find_snap_entry_t* ns = (vfs_find_snap_entry_t*)realloc(snap, ncap * sizeof(vfs_find_snap_entry_t));
                        if (ns) { snap = ns; snap_cap = ncap; }
                    }
                    if (snap_n < snap_cap) {
                        vfs_find_snap_entry_t* out_e = &snap[snap_n++];
                        strcpy(out_e->name, "buttonart.swf");
                        out_e->attrs = FILE_ATTRIBUTE_ARCHIVE;
                        out_e->size  = (uint64_t)st.st_size;
                        out_e->ct    = unix_sec_to_filetime(st.st_ctime);
                        out_e->at    = unix_sec_to_filetime(st.st_atime);
                        out_e->wt    = unix_sec_to_filetime(st.st_mtime);
                    }
                }
                char sdir_path[512];
                snprintf(sdir_path, sizeof(sdir_path), "%s/skyui", virtual_icon_cache_dir);
                DIR* sdp = opendir(sdir_path);
                if (sdp) {
                    struct dirent* de;
                    while ((de = readdir(sdp)) != NULL) {
                        size_t nlen = strlen(de->d_name);
                        if (nlen <= 4u || ascii_strcasecmp_local(de->d_name + nlen - 4u, ".swf") != 0) continue;
                        if (!wildmatch_ci(pat, de->d_name)) continue;
                        int already = 0;
                        for (size_t j = 0; j < snap_n; ++j) {
                            if (ascii_strcasecmp_local(snap[j].name, de->d_name) == 0) { already = 1; break; }
                        }
                        if (already) continue;
                        char fp[512];
                        snprintf(fp, sizeof(fp), "%s/%s", sdir_path, de->d_name);
                        struct stat sst;
                        if (stat(fp, &sst) != 0 || sst.st_size < 128) continue;
                        if (snap_n >= snap_cap) {
                            size_t ncap = snap_cap * 2u;
                            vfs_find_snap_entry_t* ns = (vfs_find_snap_entry_t*)realloc(snap, ncap * sizeof(vfs_find_snap_entry_t));
                            if (!ns) break;
                            snap = ns;
                            snap_cap = ncap;
                        }
                        vfs_find_snap_entry_t* out_e = &snap[snap_n++];
                        strncpy(out_e->name, de->d_name, sizeof(out_e->name) - 1);
                        out_e->name[sizeof(out_e->name) - 1] = '\0';
                        out_e->attrs = FILE_ATTRIBUTE_ARCHIVE;
                        out_e->size  = (uint64_t)sst.st_size;
                        out_e->ct    = unix_sec_to_filetime(sst.st_ctime);
                        out_e->at    = unix_sec_to_filetime(sst.st_atime);
                        out_e->wt    = unix_sec_to_filetime(sst.st_mtime);
                    }
                    closedir(sdp);
                }
            } else if (virtual_icon_dir_kind == 2) {
                DIR* vdp = opendir(virtual_icon_cache_dir);
                if (vdp) {
                    struct dirent* de;
                    while ((de = readdir(vdp)) != NULL) {
                        size_t nlen = strlen(de->d_name);
                        if (nlen <= 12u || ascii_strncasecmp(de->d_name, "360_", 4) != 0 ||
                            ascii_strcasecmp_local(de->d_name + nlen - 8u, ".png.dds") != 0) continue;
                        if (!wildmatch_ci(pat, de->d_name)) continue;
                        int already = 0;
                        for (size_t j = 0; j < snap_n; ++j) {
                            if (ascii_strcasecmp_local(snap[j].name, de->d_name) == 0) { already = 1; break; }
                        }
                        if (already) continue;
                        char fp[512];
                        snprintf(fp, sizeof(fp), "%s/%s", virtual_icon_cache_dir, de->d_name);
                        struct stat st;
                        if (stat(fp, &st) != 0 || st.st_size < 128) continue;
                        if (snap_n >= snap_cap) {
                            size_t ncap = snap_cap * 2u;
                            vfs_find_snap_entry_t* ns = (vfs_find_snap_entry_t*)realloc(snap, ncap * sizeof(vfs_find_snap_entry_t));
                            if (!ns) break;
                            snap = ns;
                            snap_cap = ncap;
                        }
                        vfs_find_snap_entry_t* out_e = &snap[snap_n++];
                        strncpy(out_e->name, de->d_name, sizeof(out_e->name) - 1);
                        out_e->name[sizeof(out_e->name) - 1] = '\0';
                        out_e->attrs = FILE_ATTRIBUTE_ARCHIVE;
                        out_e->size  = (uint64_t)st.st_size;
                        out_e->ct    = unix_sec_to_filetime(st.st_ctime);
                        out_e->at    = unix_sec_to_filetime(st.st_atime);
                        out_e->wt    = unix_sec_to_filetime(st.st_mtime);
                    }
                    closedir(vdp);
                }
                char edir_path[512];
                snprintf(edir_path, sizeof(edir_path), "%s/exported", virtual_icon_cache_dir);
                DIR* edp = opendir(edir_path);
                if (edp) {
                    struct dirent* de;
                    while ((de = readdir(edp)) != NULL) {
                        size_t nlen = strlen(de->d_name);
                        if (nlen <= 4u || (ascii_strcasecmp_local(de->d_name + nlen - 4u, ".gfx") != 0 &&
                                           ascii_strcasecmp_local(de->d_name + nlen - 4u, ".swf") != 0)) continue;
                        if (!wildmatch_ci(pat, de->d_name)) continue;
                        int allow_over_loose = (ascii_strcasecmp_local(de->d_name, "racesex_menu.swf") == 0);
                        if (!allow_over_loose && has_loose_interface_mod_menu(de->d_name)) continue;
                        int already = 0;
                        for (size_t j = 0; j < snap_n; ++j) {
                            if (ascii_strcasecmp_local(snap[j].name, de->d_name) == 0) { already = 1; break; }
                        }
                        if (already) continue;
                        char fp[512];
                        snprintf(fp, sizeof(fp), "%s/%s", edir_path, de->d_name);
                        struct stat est;
                        if (stat(fp, &est) != 0 || est.st_size < 128) continue;
                        if (snap_n >= snap_cap) {
                            size_t ncap = snap_cap * 2u;
                            vfs_find_snap_entry_t* ns = (vfs_find_snap_entry_t*)realloc(snap, ncap * sizeof(vfs_find_snap_entry_t));
                            if (!ns) break;
                            snap = ns;
                            snap_cap = ncap;
                        }
                        vfs_find_snap_entry_t* out_e = &snap[snap_n++];
                        strncpy(out_e->name, de->d_name, sizeof(out_e->name) - 1);
                        out_e->name[sizeof(out_e->name) - 1] = '\0';
                        out_e->attrs = FILE_ATTRIBUTE_ARCHIVE;
                        out_e->size  = (uint64_t)est.st_size;
                        out_e->ct    = unix_sec_to_filetime(est.st_ctime);
                        out_e->at    = unix_sec_to_filetime(est.st_atime);
                        out_e->wt    = unix_sec_to_filetime(est.st_mtime);
                    }
                    closedir(edp);
                }
            } else if (virtual_icon_dir_kind == 3) {
                /* Virtual Data/Interface/racemenu/ dir: advertise patched buttonart.swf */
                char rm_path[512];
                snprintf(rm_path, sizeof(rm_path), "%s/racemenu_buttonart.swf", virtual_icon_cache_dir);
                struct stat st;
                int has_rm = (stat(rm_path, &st) == 0 && st.st_size >= 128);
                if (!has_rm) {
                    snprintf(rm_path, sizeof(rm_path), "%s/skyui_buttonart.swf", virtual_icon_cache_dir);
                    has_rm = (stat(rm_path, &st) == 0 && st.st_size >= 128);
                }
                int dup = 0;
                for (size_t j = 0; j < snap_n; ++j) {
                    if (ascii_strcasecmp_local(snap[j].name, "buttonart.swf") == 0) { dup = 1; break; }
                }
                if (!dup && has_rm && wildmatch_ci(pat, "buttonart.swf")) {
                    if (snap_n >= snap_cap) {
                        size_t ncap = snap_cap * 2u;
                        vfs_find_snap_entry_t* ns = (vfs_find_snap_entry_t*)realloc(snap, ncap * sizeof(vfs_find_snap_entry_t));
                        if (ns) { snap = ns; snap_cap = ncap; }
                    }
                    if (snap_n < snap_cap) {
                        vfs_find_snap_entry_t* out_e = &snap[snap_n++];
                        strcpy(out_e->name, "buttonart.swf");
                        out_e->attrs = FILE_ATTRIBUTE_ARCHIVE;
                        out_e->size  = (uint64_t)st.st_size;
                        out_e->ct    = unix_sec_to_filetime(st.st_ctime);
                        out_e->at    = unix_sec_to_filetime(st.st_atime);
                        out_e->wt    = unix_sec_to_filetime(st.st_mtime);
                    }
                }
            }
        }
        if (snap && snap_n > 0u) {
            vfs_lock();
            int slot = -1;
            for (int i = 0; i < MAX_VFS_FINDERS; ++i) {
                if (!s_finders[i].in_use) {
                    s_finders[i].in_use = 1;
                    s_finders[i].dirp = NULL;
                    s_finders[i].snap = snap;
                    s_finders[i].snap_count = snap_n;
                    s_finders[i].snap_pos = 0u;
                    strncpy(s_finders[i].dir_native, dir_path, sizeof(s_finders[i].dir_native) - 1);
                    strncpy(s_finders[i].pattern, pat, sizeof(s_finders[i].pattern) - 1);
                    slot = i;
                    break;
                }
            }
            vfs_unlock();
            if (slot >= 0) {
                HANDLE h = (HANDLE)(uintptr_t)(0x21000000u | (uint32_t)(slot + 1));
                if (skyrecom_find_next_file_a(h, out_data)) return h;
                skyrecom_find_close(h);
            } else {
                free(snap);
            }
        } else if (snap) {
            free(snap);
        }
    }

    if (__atomic_load_n(&s_oneshot_native_active, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&s_oneshot_saves_enumerated, __ATOMIC_ACQUIRE)) {
        if (str_contains_ci(resolved, "/saves/") || str_contains_ci(lpFileName, ".ess")) {
            __atomic_store_n(&s_oneshot_saves_enumerated, 1, __ATOMIC_RELEASE);
            fprintf(stderr, "[VFS:ONESHOT] MainMenu saves enumeration detected ('%s') — arming native BGSSaveLoadManager::Load\n",
                    lpFileName);
        }
    }

    if (dir_exists == 0) {
        skyrecom_set_last_error(2u);
        return INVALID_HANDLE_VALUE;
    }

    /* Serve enumeration directly from O(1) metadata directory cache (eliminates 15x-BSA FUSE storm!) */
    uint32_t cur_gen = __atomic_load_n(&s_dir_cache_gen, __ATOMIC_ACQUIRE);
    pthread_mutex_lock(&s_dir_cache_mtx);
    int cslot = dir_cache_get_or_load_locked(dir_path, cur_gen);
    vfs_dir_cache_slot_t* ds = &s_dir_cache[cslot];
    if (!ds->exists && !inject_large_fonts && !inject_iface_subdirs) {
        pthread_mutex_unlock(&s_dir_cache_mtx);
        skyrecom_set_last_error(2u);
        return INVALID_HANDLE_VALUE;
    }

    if (ds->complete || !ds->exists) {
        size_t base_cnt = ds->exists ? ds->count : 0u;
        size_t cap = (base_cnt < 16u) ? 16u : base_cnt;
        vfs_find_snap_entry_t* snap = (vfs_find_snap_entry_t*)malloc(cap * sizeof(vfs_find_snap_entry_t));
        size_t snap_n = 0u;
        if (snap) {
            for (size_t i = 0; i < base_cnt; ++i) {
                vfs_dir_entry_t* e = &ds->entries[i];
                if (!wildmatch_ci(pat, e->name)) continue;
                if (e->is_dir == 2u) {
                    if (!dir_cache_ensure_stat_locked(ds, i)) continue;
                }
                if (e->is_dir == 0u && !e->has_stat) {
                    if (!dir_cache_ensure_stat_locked(ds, i)) continue;
                }
                if (snap_n >= cap) {
                    size_t ncap = cap * 2u;
                    vfs_find_snap_entry_t* ns = (vfs_find_snap_entry_t*)realloc(snap, ncap * sizeof(vfs_find_snap_entry_t));
                    if (!ns) break;
                    snap = ns;
                    cap = ncap;
                }
                vfs_find_snap_entry_t* out_e = &snap[snap_n++];
                const char* ename = (virtual_exact_name[0] != '\0') ? virtual_exact_name : e->name;
                strncpy(out_e->name, ename, sizeof(out_e->name) - 1);
                out_e->name[sizeof(out_e->name) - 1] = '\0';
                if (e->is_dir == 1u) {
                    out_e->attrs = FILE_ATTRIBUTE_DIRECTORY;
                    out_e->size  = 0u;
                    out_e->ct = out_e->at = out_e->wt = 0u;
                } else {
                    out_e->attrs = FILE_ATTRIBUTE_ARCHIVE;
                    out_e->size  = e->size;
                    out_e->ct    = unix_sec_to_filetime(e->ctime);
                    out_e->at    = unix_sec_to_filetime(e->atime);
                    out_e->wt    = unix_sec_to_filetime(e->mtime);
                }
            }
            if (inject_iface_subdirs) {
                int vtheme = __atomic_load_n(&s_button_icon_theme, __ATOMIC_ACQUIRE);
                const char* vtdir = button_icon_theme_dir(vtheme);
                int has_racemenu_cache = 0;
                if (vtdir && s_game_root[0]) {
                    char rm_chk[512];
                    snprintf(rm_chk, sizeof(rm_chk), "%s/SKYRECOM/Recomp/Cache/btn_icons/%s/racemenu_buttonart.swf",
                             s_game_root, vtdir);
                    struct stat rmst;
                    if (stat(rm_chk, &rmst) == 0 && rmst.st_size >= 128) has_racemenu_cache = 1;
                }
                static const char* k_vdirs[3] = { "skyui", "exported", "racemenu" };
                int vdir_cnt = has_racemenu_cache ? 3 : 2;
                for (int vd = 0; vd < vdir_cnt; ++vd) {
                    if (!wildmatch_ci(pat, k_vdirs[vd])) continue;
                    int already = 0;
                    for (size_t j = 0; j < snap_n; ++j) {
                        if (ascii_strcasecmp_local(snap[j].name, k_vdirs[vd]) == 0) { already = 1; break; }
                    }
                    if (already) continue;
                    if (snap_n >= cap) {
                        size_t ncap = cap * 2u;
                        vfs_find_snap_entry_t* ns = (vfs_find_snap_entry_t*)realloc(snap, ncap * sizeof(vfs_find_snap_entry_t));
                        if (!ns) break;
                        snap = ns;
                        cap = ncap;
                    }
                    vfs_find_snap_entry_t* out_e = &snap[snap_n++];
                    strcpy(out_e->name, k_vdirs[vd]);
                    out_e->attrs = FILE_ATTRIBUTE_DIRECTORY;
                    out_e->size = 0u;
                    out_e->ct = out_e->at = out_e->wt = 0u;
                }
                /* Also advertise virtual patched Vanilla/SkyUI menu SWFs (e.g. statsmenu.swf, quest_journal.swf, ...) */
                if (vtdir && s_game_root[0]) {
                    char vdir_path[512];
                    snprintf(vdir_path, sizeof(vdir_path), "%s/SKYRECOM/Recomp/Cache/btn_icons/%s/vanilla",
                             s_game_root, vtdir);
                    DIR* vdp = opendir(vdir_path);
                    if (vdp) {
                        struct dirent* vde;
                        while ((vde = readdir(vdp)) != NULL) {
                            size_t vnlen = strlen(vde->d_name);
                            if (vnlen <= 4u || ascii_strcasecmp_local(vde->d_name + vnlen - 4u, ".swf") != 0) continue;
                            if (!wildmatch_ci(pat, vde->d_name)) continue;
                            int already = 0;
                            for (size_t j = 0; j < snap_n; ++j) {
                                if (ascii_strcasecmp_local(snap[j].name, vde->d_name) == 0) { already = 1; break; }
                            }
                            if (already) continue;
                            char vfp[512];
                            snprintf(vfp, sizeof(vfp), "%s/%s", vdir_path, vde->d_name);
                            struct stat vst;
                            if (stat(vfp, &vst) != 0 || vst.st_size < 128) continue;
                            if (snap_n >= cap) {
                                size_t ncap = cap * 2u;
                                vfs_find_snap_entry_t* ns = (vfs_find_snap_entry_t*)realloc(snap, ncap * sizeof(vfs_find_snap_entry_t));
                                if (!ns) break;
                                snap = ns;
                                cap = ncap;
                            }
                            vfs_find_snap_entry_t* out_e = &snap[snap_n++];
                            strncpy(out_e->name, vde->d_name, sizeof(out_e->name) - 1);
                            out_e->name[sizeof(out_e->name) - 1] = '\0';
                            out_e->attrs = FILE_ATTRIBUTE_ARCHIVE;
                            out_e->size  = (uint64_t)vst.st_size;
                            out_e->ct    = unix_sec_to_filetime(vst.st_ctime);
                            out_e->at    = unix_sec_to_filetime(vst.st_atime);
                            out_e->wt    = unix_sec_to_filetime(vst.st_mtime);
                        }
                        closedir(vdp);
                    }
                }
            }
            /* Advertise virtual Data/Interface dir when walking Data/* with Large Fonts enabled */
            if (inject_data_iface_dir && wildmatch_ci(pat, "Interface")) {
                int already = 0;
                for (size_t j = 0; j < snap_n; ++j) {
                    if (ascii_strcasecmp_local(snap[j].name, "Interface") == 0) { already = 1; break; }
                }
                if (!already) {
                    if (snap_n >= cap) {
                        size_t ncap = cap * 2u;
                        vfs_find_snap_entry_t* ns = (vfs_find_snap_entry_t*)realloc(snap, ncap * sizeof(vfs_find_snap_entry_t));
                        if (ns) { snap = ns; cap = ncap; }
                    }
                    if (snap_n < cap) {
                        vfs_find_snap_entry_t* out_e = &snap[snap_n++];
                        strcpy(out_e->name, "Interface");
                        out_e->attrs = FILE_ATTRIBUTE_DIRECTORY;
                        out_e->size = 0u;
                        out_e->ct = out_e->at = out_e->wt = 0u;
                    }
                }
            }
            /* Advertise virtual Large Font (Mobile) scaled SWFs (SKYRECOM/Recomp/Cache/large_fonts/fonts_*.swf)
             * so BSResource::LooseFileLocation discovers & prioritizes them over Skyrim - Interface.bsa! */
            if (inject_large_fonts && s_game_root[0]) {
                char lfdir[512];
                snprintf(lfdir, sizeof(lfdir), "%s/SKYRECOM/Recomp/Cache/large_fonts", s_game_root);
                DIR* ldp = opendir(lfdir);
                if (ldp) {
                    struct dirent* lde;
                    while ((lde = readdir(ldp)) != NULL) {
                        size_t lnlen = strlen(lde->d_name);
                        if (lnlen < 10u || ascii_strncasecmp(lde->d_name, "fonts_", 6) != 0 ||
                            ascii_strcasecmp_local(lde->d_name + lnlen - 4u, ".swf") != 0) continue;
                        if (!wildmatch_ci(pat, lde->d_name)) continue;
                        char lfp[512];
                        snprintf(lfp, sizeof(lfp), "%s/%s", lfdir, lde->d_name);
                        struct stat lst;
                        if (stat(lfp, &lst) != 0 || lst.st_size < 128) continue;
                        int updated = 0;
                        for (size_t j = 0; j < snap_n; ++j) {
                            if (ascii_strcasecmp_local(snap[j].name, lde->d_name) == 0) {
                                snap[j].attrs = FILE_ATTRIBUTE_ARCHIVE;
                                snap[j].size  = (uint64_t)lst.st_size;
                                snap[j].ct    = unix_sec_to_filetime(lst.st_ctime);
                                snap[j].at    = unix_sec_to_filetime(lst.st_atime);
                                snap[j].wt    = unix_sec_to_filetime(lst.st_mtime);
                                updated = 1;
                                break;
                            }
                        }
                        if (updated) continue;
                        if (snap_n >= cap) {
                            size_t ncap = cap * 2u;
                            vfs_find_snap_entry_t* ns = (vfs_find_snap_entry_t*)realloc(snap, ncap * sizeof(vfs_find_snap_entry_t));
                            if (!ns) break;
                            snap = ns;
                            cap = ncap;
                        }
                        vfs_find_snap_entry_t* out_e = &snap[snap_n++];
                        strncpy(out_e->name, lde->d_name, sizeof(out_e->name) - 1);
                        out_e->name[sizeof(out_e->name) - 1] = '\0';
                        out_e->attrs = FILE_ATTRIBUTE_ARCHIVE;
                        out_e->size  = (uint64_t)lst.st_size;
                        out_e->ct    = unix_sec_to_filetime(lst.st_ctime);
                        out_e->at    = unix_sec_to_filetime(lst.st_atime);
                        out_e->wt    = unix_sec_to_filetime(lst.st_mtime);
                    }
                    closedir(ldp);
                }
            }
            if (snap_n == 0u && wildmatch_ci(pat, ".")) {
                vfs_find_snap_entry_t* out_e = &snap[snap_n++];
                strcpy(out_e->name, ".");
                out_e->attrs = FILE_ATTRIBUTE_DIRECTORY;
                out_e->size = 0u;
                out_e->ct = out_e->at = out_e->wt = 0u;
            }
        }
        pthread_mutex_unlock(&s_dir_cache_mtx);

        if (!snap || snap_n == 0u) {
            if (snap) free(snap);
            skyrecom_set_last_error(2u);
            return INVALID_HANDLE_VALUE;
        }
        vfs_lock();
        int slot = -1;
        for (int i = 0; i < MAX_VFS_FINDERS; ++i) {
            if (!s_finders[i].in_use) {
                s_finders[i].in_use = 1;
                s_finders[i].dirp = NULL;
                s_finders[i].snap = snap;
                s_finders[i].snap_count = snap_n;
                s_finders[i].snap_pos = 0u;
                strncpy(s_finders[i].dir_native, dir_path, sizeof(s_finders[i].dir_native) - 1);
                strncpy(s_finders[i].pattern, pat, sizeof(s_finders[i].pattern) - 1);
                slot = i;
                break;
            }
        }
        vfs_unlock();
        if (slot < 0) {
            free(snap);
            return INVALID_HANDLE_VALUE;
        }
        HANDLE h = (HANDLE)(uintptr_t)(0x21000000u | (uint32_t)(slot + 1));
        if (!skyrecom_find_next_file_a(h, out_data)) {
            skyrecom_find_close(h);
            skyrecom_set_last_error(2u);
            return INVALID_HANDLE_VALUE;
        }
        return h;
    }
    pthread_mutex_unlock(&s_dir_cache_mtx);

    /* Fallback for directories exceeding VFS_DIR_MAX_ENTRIES */
    DIR* dp = opendir(dir_path);
    if (!dp) {
        skyrecom_set_last_error(2u);
        return INVALID_HANDLE_VALUE;
    }

    vfs_lock();
    int slot = -1;
    for (int i = 0; i < MAX_VFS_FINDERS; ++i) {
        if (!s_finders[i].in_use) {
            s_finders[i].in_use = 1;
            s_finders[i].dirp = dp;
            s_finders[i].snap = NULL;
            s_finders[i].snap_count = 0u;
            s_finders[i].snap_pos = 0u;
            strncpy(s_finders[i].dir_native, dir_path, sizeof(s_finders[i].dir_native) - 1);
            strncpy(s_finders[i].pattern, pat, sizeof(s_finders[i].pattern) - 1);
            slot = i;
            break;
        }
    }
    vfs_unlock();

    if (slot < 0) {
        closedir(dp);
        return INVALID_HANDLE_VALUE;
    }
    HANDLE h = (HANDLE)(uintptr_t)(0x21000000u | (uint32_t)(slot + 1));
    if (!skyrecom_find_next_file_a(h, out_data)) {
        skyrecom_find_close(h);
        skyrecom_set_last_error(2u);
        return INVALID_HANDLE_VALUE;
    }
    return h;
#endif
}

BOOL skyrecom_find_next_file_a(HANDLE hFind, SKYRECOM_WIN32_FIND_DATAA* out_data) {
    int idx = vfs_find_handle_to_index(hFind);
    if (idx < 0 || !s_finders[idx].in_use || !out_data) {
        skyrecom_set_last_error(6u);
        return FALSE;
    }
#if defined(_WIN32)
    WIN32_FIND_DATAA wfd;
    if (!FindNextFileA(s_finders[idx].hFind, &wfd)) {
        skyrecom_set_last_error(18u /* ERROR_NO_MORE_FILES */);
        return FALSE;
    }
    memcpy(out_data, &wfd, sizeof(SKYRECOM_WIN32_FIND_DATAA));
    return TRUE;
#else
    if (s_finders[idx].snap) {
        if (s_finders[idx].snap_pos >= s_finders[idx].snap_count) {
            skyrecom_set_last_error(18u);
            return FALSE;
        }
        const vfs_find_snap_entry_t* e = &s_finders[idx].snap[s_finders[idx].snap_pos++];
        fill_find_data_from_stat(out_data, e->name, e->attrs, e->size, e->ct, e->at, e->wt);
        return TRUE;
    }
    struct dirent* ent;
    while (s_finders[idx].dirp && (ent = readdir(s_finders[idx].dirp)) != NULL) {
        if (!wildmatch_ci(s_finders[idx].pattern, ent->d_name)) continue;
        char full[768];
        snprintf(full, sizeof(full), "%s/%s", s_finders[idx].dir_native, ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        uint32_t attr = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
        fill_find_data_from_stat(out_data, ent->d_name, attr, (uint64_t)st.st_size,
                                 unix_sec_to_filetime(st.st_ctime),
                                 unix_sec_to_filetime(st.st_atime),
                                 unix_sec_to_filetime(st.st_mtime));
        return TRUE;
    }
    skyrecom_set_last_error(18u);
    return FALSE;
#endif
}

BOOL skyrecom_find_close(HANDLE hFind) {
    int idx = vfs_find_handle_to_index(hFind);
    if (idx < 0 || !s_finders[idx].in_use) return FALSE;
    vfs_lock();
#if defined(_WIN32)
    if (s_finders[idx].hFind != INVALID_HANDLE_VALUE) {
        FindClose(s_finders[idx].hFind);
        s_finders[idx].hFind = INVALID_HANDLE_VALUE;
    }
#else
    if (s_finders[idx].dirp) {
        closedir(s_finders[idx].dirp);
        s_finders[idx].dirp = NULL;
    }
    if (s_finders[idx].snap) {
        free(s_finders[idx].snap);
        s_finders[idx].snap = NULL;
    }
    s_finders[idx].snap_count = 0u;
    s_finders[idx].snap_pos = 0u;
#endif
    s_finders[idx].in_use = 0;
    vfs_unlock();
    return TRUE;
}

/* ============================================================================
 * Win32 PrivateProfile (INI) APIs over VFS
 * ============================================================================ */
static char* trim_ws(char* s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    return s;
}

static DWORD skyrecom_profile_read_native_internal(const char* lpAppName, const char* lpKeyName, const char* lpDefault,
                                                   char* lpReturnedString, DWORD nSize, const char* path, int throttle_stat);

static int vfs_resolve_ini_path(const char* lpFileName, char* out_resolved, size_t out_cap) {
    if (!lpFileName || !*lpFileName || !out_resolved || out_cap == 0u) return 0;
    int hit = 0;
    vfs_lock();
    for (int i = 0; i < MAX_INI_PATH_CACHE; ++i) {
        if (s_ini_path_cache[i].used && strcmp(s_ini_path_cache[i].key, lpFileName) == 0) {
            snprintf(out_resolved, out_cap, "%s", s_ini_path_cache[i].resolved);
            hit = 1;
            break;
        }
    }
    vfs_unlock();
    if (hit) return out_resolved[0] != '\0';
    if (skyrecom_vfs_resolve_path(lpFileName, out_resolved, out_cap) == 0) {
        vfs_lock();
        ini_path_cache_t* slot = &s_ini_path_cache[s_ini_path_cache_next];
        s_ini_path_cache_next = (s_ini_path_cache_next + 1) % MAX_INI_PATH_CACHE;
        slot->used = 1;
        snprintf(slot->key, sizeof(slot->key), "%s", lpFileName);
        snprintf(slot->resolved, sizeof(slot->resolved), "%s", out_resolved);
        vfs_unlock();
        return 1;
    }
    return 0;
}

static char* strip_utf8_bom(char* s) {
    if ((unsigned char)s[0] == 0xEFu && (unsigned char)s[1] == 0xBBu && (unsigned char)s[2] == 0xBFu) {
        return s + 3;
    }
    return s;
}

/* Append one NUL-terminated item into a Win32 double-NUL-terminated PrivateProfile buffer.
 * Matches Windows kernel32 exact truncation rule: returns 1 if truncated (buffer finalized
 * with double-NUL and *io_pos set to nSize - 2), 0 if appended normally. */
static int ini_multisz_append(char* buf, DWORD nSize, DWORD* io_pos, const char* item) {
    DWORD limit = nSize - 2u;
    DWORD pos = *io_pos;
    size_t len = strlen(item);
    if ((uint64_t)pos + (uint64_t)len + 1ull <= (uint64_t)limit) {
        if (len > 0u) memcpy(buf + pos, item, len);
        buf[pos + (DWORD)len] = '\0';
        *io_pos = pos + (DWORD)len + 1u;
        return 0;
    }
    DWORD avail = (pos < limit) ? (limit - pos) : 0u;
    if (avail > 0u) memcpy(buf + pos, item, avail);
    buf[limit] = '\0';
    buf[limit + 1u] = '\0';
    *io_pos = limit;
    return 1;
}

DWORD skyrecom_get_private_profile_section_names_a(char* lpszReturnBuffer, DWORD nSize, const char* lpFileName) {
    if (!lpszReturnBuffer || nSize == 0u) return 0u;
    if (nSize == 1u) {
        lpszReturnBuffer[0] = '\0';
        return 0u;
    }
    lpszReturnBuffer[0] = '\0';
    lpszReturnBuffer[1] = '\0';

    char resolved[512];
    if (!vfs_resolve_ini_path(lpFileName, resolved, sizeof(resolved))) return 0u;
    FILE* fp = fopen(resolved, "rb");
    if (!fp) return 0u;

    DWORD pos = 0u;
    int first_line = 1;
    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        char* p = first_line ? strip_utf8_bom(line) : line;
        first_line = 0;
        char* s = trim_ws(p);
        if (*s != '[') continue;
        char* end = strchr(s + 1, ']');
        if (!end) continue;
        *end = '\0';
        char* sec = trim_ws(s + 1);
        if (*sec == '\0') continue;
        if (ini_multisz_append(lpszReturnBuffer, nSize, &pos, sec)) {
            fclose(fp);
            return pos;
        }
    }
    fclose(fp);
    lpszReturnBuffer[pos] = '\0';
    return pos;
}

DWORD skyrecom_get_private_profile_section_a(const char* lpAppName, char* lpReturnedString,
                                             DWORD nSize, const char* lpFileName) {
    if (!lpReturnedString || nSize == 0u) return 0u;
    if (nSize == 1u) {
        lpReturnedString[0] = '\0';
        return 0u;
    }
    lpReturnedString[0] = '\0';
    lpReturnedString[1] = '\0';
    if (!lpAppName) return 0u;

    char resolved[512];
    if (!vfs_resolve_ini_path(lpFileName, resolved, sizeof(resolved))) return 0u;
    FILE* fp = fopen(resolved, "rb");
    if (!fp) return 0u;

    DWORD pos = 0u;
    int in_sec = 0;
    int first_line = 1;
    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        char* p = first_line ? strip_utf8_bom(line) : line;
        first_line = 0;
        char* s = trim_ws(p);
        if (*s == '\0' || *s == ';' || *s == '#') continue;
        if (*s == '[') {
            char* end = strchr(s + 1, ']');
            if (end) {
                *end = '\0';
                int match = (ascii_strcasecmp_local(trim_ws(s + 1), lpAppName) == 0);
                if (in_sec && !match) break; /* Win32 reads first matching section */
                in_sec = match;
            }
            continue;
        }
        if (!in_sec) continue;

        char formatted[1024];
        const char* item = s;
        char* eq = strchr(s, '=');
        if (eq) {
            *eq = '\0';
            char* k = trim_ws(s);
            char* v = trim_ws(eq + 1);
            snprintf(formatted, sizeof(formatted), "%s=%s", k, v);
            item = formatted;
        }
        if (ini_multisz_append(lpReturnedString, nSize, &pos, item)) {
            fclose(fp);
            return pos;
        }
    }
    fclose(fp);
    lpReturnedString[pos] = '\0';
    return pos;
}

static DWORD skyrecom_get_private_profile_section_keys_a(const char* lpAppName, char* lpReturnedString,
                                                         DWORD nSize, const char* lpFileName) {
    if (!lpReturnedString || nSize == 0u) return 0u;
    if (nSize == 1u) {
        lpReturnedString[0] = '\0';
        return 0u;
    }
    lpReturnedString[0] = '\0';
    lpReturnedString[1] = '\0';
    if (!lpAppName) return 0u;

    char resolved[512];
    if (!vfs_resolve_ini_path(lpFileName, resolved, sizeof(resolved))) return 0u;
    FILE* fp = fopen(resolved, "rb");
    if (!fp) return 0u;

    DWORD pos = 0u;
    int in_sec = 0;
    int first_line = 1;
    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        char* p = first_line ? strip_utf8_bom(line) : line;
        first_line = 0;
        char* s = trim_ws(p);
        if (*s == '\0' || *s == ';' || *s == '#') continue;
        if (*s == '[') {
            char* end = strchr(s + 1, ']');
            if (end) {
                *end = '\0';
                int match = (ascii_strcasecmp_local(trim_ws(s + 1), lpAppName) == 0);
                if (in_sec && !match) break;
                in_sec = match;
            }
            continue;
        }
        if (!in_sec) continue;
        char* eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char* k = trim_ws(s);
        if (*k == '\0') continue;
        if (ini_multisz_append(lpReturnedString, nSize, &pos, k)) {
            fclose(fp);
            return pos;
        }
    }
    fclose(fp);
    lpReturnedString[pos] = '\0';
    return pos;
}

DWORD skyrecom_get_private_profile_string_a(const char* lpAppName, const char* lpKeyName, const char* lpDefault,
                                            char* lpReturnedString, DWORD nSize, const char* lpFileName) {
    /* Win32 special enumeration forms: lpAppName == NULL -> all sections; lpKeyName == NULL -> all keys */
    if (!lpAppName) {
        return skyrecom_get_private_profile_section_names_a(lpReturnedString, nSize, lpFileName);
    }
    if (!lpKeyName) {
        return skyrecom_get_private_profile_section_keys_a(lpAppName, lpReturnedString, nSize, lpFileName);
    }
    char resolved[512];
    const char* path = vfs_resolve_ini_path(lpFileName, resolved, sizeof(resolved)) ? resolved : NULL;
    return skyrecom_profile_read_native_internal(lpAppName, lpKeyName, lpDefault, lpReturnedString, nSize, path, 1);
}

DWORD skyrecom_profile_read_native(const char* lpAppName, const char* lpKeyName, const char* lpDefault,
                                   char* lpReturnedString, DWORD nSize, const char* path) {
    return skyrecom_profile_read_native_internal(lpAppName, lpKeyName, lpDefault, lpReturnedString, nSize, path, 0);
}

static DWORD skyrecom_profile_read_native_internal(const char* lpAppName, const char* lpKeyName, const char* lpDefault,
                                                   char* lpReturnedString, DWORD nSize, const char* path, int throttle_stat) {
    if (!lpReturnedString || nSize == 0u) return 0u;
    const char* def = lpDefault ? lpDefault : "";
    int found = 0;

    if (path && lpAppName && lpKeyName) {
        uint64_t now_ms = vfs_monotonic_ms();
        vfs_lock();
        ini_cache_file_t* slot = NULL;
        for (int i = 0; i < MAX_INI_CACHE_FILES; ++i) {
            if (s_ini_cache[i].used && strcmp(s_ini_cache[i].path, path) == 0) {
                slot = &s_ini_cache[i];
                break;
            }
        }
        int need_stat = (!slot || !throttle_stat || (now_ms - slot->last_stat_ms) >= 1000ULL);
        vfs_unlock();

        int cur_exists = 0;
        int64_t cur_size = 0, cur_mtime = 0;
        if (need_stat) {
            vfs_stat_sig(path, &cur_exists, &cur_size, &cur_mtime);
        }

        vfs_lock();
        slot = NULL;
        for (int i = 0; i < MAX_INI_CACHE_FILES; ++i) {
            if (s_ini_cache[i].used && strcmp(s_ini_cache[i].path, path) == 0) {
                slot = &s_ini_cache[i];
                break;
            }
        }
        if (slot && need_stat) {
            if (slot->exists != cur_exists || slot->size != cur_size || slot->mtime_sec != cur_mtime) {
                slot->used = 0;
                slot = NULL;
            } else {
                slot->last_stat_ms = now_ms;
            }
        }
        if (!slot) {
            if (!need_stat) {
                vfs_unlock();
                vfs_stat_sig(path, &cur_exists, &cur_size, &cur_mtime);
                vfs_lock();
            }
            slot = &s_ini_cache[s_ini_cache_next];
            s_ini_cache_next = (s_ini_cache_next + 1) % MAX_INI_CACHE_FILES;
            slot->used = 1;
            strncpy(slot->path, path, sizeof(slot->path) - 1);
            slot->path[sizeof(slot->path) - 1] = '\0';
            slot->exists = cur_exists;
            slot->size = cur_size;
            slot->mtime_sec = cur_mtime;
            slot->last_stat_ms = now_ms;
            slot->count = 0;
            slot->complete = 1;
            if (cur_exists) {
                FILE* fp = fopen(path, "rb");
                if (fp) {
                    char line[1024];
                    char cur_sec[64] = "";
                    while (fgets(line, sizeof(line), fp)) {
                        char* s = trim_ws(line);
                        if (*s == '\0' || *s == ';' || *s == '#') continue;
                        if (*s == '[') {
                            char* end = strchr(s + 1, ']');
                            if (end) {
                                *end = '\0';
                                char* sn = trim_ws(s + 1);
                                strncpy(cur_sec, sn, sizeof(cur_sec) - 1);
                                cur_sec[sizeof(cur_sec) - 1] = '\0';
                            }
                        } else if (cur_sec[0]) {
                            char* eq = strchr(s, '=');
                            if (eq) {
                                *eq = '\0';
                                char* k = trim_ws(s);
                                char* v = trim_ws(eq + 1);
                                if (slot->count < MAX_INI_CACHE_ENTRIES) {
                                    ini_kv_t* kv = &slot->entries[slot->count++];
                                    strncpy(kv->sec, cur_sec, sizeof(kv->sec) - 1);
                                    kv->sec[sizeof(kv->sec) - 1] = '\0';
                                    strncpy(kv->key, k, sizeof(kv->key) - 1);
                                    kv->key[sizeof(kv->key) - 1] = '\0';
                                    strncpy(kv->val, v, sizeof(kv->val) - 1);
                                    kv->val[sizeof(kv->val) - 1] = '\0';
                                } else {
                                    slot->complete = 0;
                                    break;
                                }
                            }
                        }
                    }
                    fclose(fp);
                } else {
                    slot->complete = 0;
                }
            }
        }
        if (slot->complete) {
            if (slot->exists) {
                for (int i = 0; i < slot->count; ++i) {
                    if (ascii_strcasecmp_local(slot->entries[i].sec, lpAppName) == 0 &&
                        ascii_strcasecmp_local(slot->entries[i].key, lpKeyName) == 0) {
                        strncpy(lpReturnedString, slot->entries[i].val, nSize - 1u);
                        lpReturnedString[nSize - 1u] = '\0';
                        found = 1;
                        break;
                    }
                }
            }
            vfs_unlock();
            goto done_read;
        }
        vfs_unlock();

        /* Fallback scan if INI exceeded MAX_INI_CACHE_ENTRIES */
        FILE* fp = fopen(path, "rb");
        if (fp) {
            char line[1024];
            int in_sec = 0;
            while (fgets(line, sizeof(line), fp)) {
                char* s = trim_ws(line);
                if (*s == '\0' || *s == ';' || *s == '#') continue;
                if (*s == '[') {
                    char* end = strchr(s + 1, ']');
                    if (end) {
                        *end = '\0';
                        in_sec = (ascii_strcasecmp_local(trim_ws(s + 1), lpAppName) == 0);
                    }
                } else if (in_sec) {
                    char* eq = strchr(s, '=');
                    if (eq) {
                        *eq = '\0';
                        char* k = trim_ws(s);
                        if (ascii_strcasecmp_local(k, lpKeyName) == 0) {
                            char* v = trim_ws(eq + 1);
                            strncpy(lpReturnedString, v, nSize - 1u);
                            lpReturnedString[nSize - 1u] = '\0';
                            found = 1;
                            break;
                        }
                    }
                }
            }
            fclose(fp);
        }
    }

done_read:
    if (!found) {
        strncpy(lpReturnedString, def, nSize - 1u);
        lpReturnedString[nSize - 1u] = '\0';
    }

    if (path && lpAppName && lpKeyName &&
        ascii_strcasecmp_local(lpAppName, "General") == 0 &&
        ascii_strcasecmp_local(lpKeyName, "sStartingConsoleCommand") == 0 &&
        is_skyrim_ini_path(path)) {
        vfs_lock();
        if (s_oneshot_load_save[0] != '\0') {
            char save_copy[260];
            snprintf(save_copy, sizeof(save_copy), "%s", s_oneshot_load_save);
            s_oneshot_load_save[0] = '\0';
            vfs_unlock();

            char orig_val[512];
            snprintf(orig_val, sizeof(orig_val), "%s", found ? lpReturnedString : "");
            if (orig_val[0] != '\0') {
                snprintf(lpReturnedString, nSize, "%s; load \"%s\"", orig_val, save_copy);
            } else {
                snprintf(lpReturnedString, nSize, "load \"%s\"", save_copy);
            }
            fprintf(stderr, "[VFS:ONESHOT] GetPrivateProfileStringA(General, sStartingConsoleCommand) -> '%s'\n",
                    lpReturnedString);
            return (DWORD)strlen(lpReturnedString);
        }
        vfs_unlock();
    }
    return (DWORD)strlen(lpReturnedString);
}

UINT skyrecom_get_private_profile_int_a(const char* lpAppName, const char* lpKeyName, INT nDefault, const char* lpFileName) {
    char buf[128];
    DWORD n = skyrecom_get_private_profile_string_a(lpAppName, lpKeyName, "", buf, sizeof(buf), lpFileName);
    if (n == 0u) return (UINT)nDefault;
    return (UINT)strtol(buf, NULL, 0);
}

BOOL skyrecom_write_private_profile_string_a(const char* lpAppName, const char* lpKeyName,
                                             const char* lpString, const char* lpFileName) {
    if (!lpFileName || !lpAppName || !lpKeyName) return FALSE;
    char resolved[512];
    if (skyrecom_vfs_resolve_path(lpFileName, resolved, sizeof(resolved)) != 0) return FALSE;
    ensure_parent_dirs(resolved);
    return skyrecom_profile_write_native(lpAppName, lpKeyName, lpString, resolved);
}

BOOL skyrecom_profile_write_native(const char* lpAppName, const char* lpKeyName,
                                   const char* lpString, const char* resolved) {
    /* Read existing lines, update key in section or append */
    FILE* fp = fopen(resolved, "rb");
    char* lines[2048];
    int line_count = 0;
    if (fp) {
        char buf[1024];
        while (line_count < 2048 && fgets(buf, sizeof(buf), fp)) {
            size_t len = strlen(buf);
            while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) buf[--len] = '\0';
#if defined(_WIN32)
            lines[line_count++] = _strdup(buf);
#else
            lines[line_count++] = strdup(buf);
#endif
        }
        fclose(fp);
    }

    int in_sec = 0, sec_found = 0, key_written = 0;
    int sec_end_idx = line_count;
    for (int i = 0; i < line_count; ++i) {
        char copy[1024];
        strncpy(copy, lines[i], sizeof(copy) - 1);
        copy[sizeof(copy) - 1] = '\0';
        char* s = trim_ws(copy);
        if (*s == '[') {
            if (in_sec && !key_written) sec_end_idx = i;
            char* end = strchr(s + 1, ']');
            if (end) {
                *end = '\0';
                in_sec = (ascii_strcasecmp_local(trim_ws(s + 1), lpAppName) == 0);
                if (in_sec) sec_found = 1;
            }
        } else if (in_sec) {
            char* eq = strchr(s, '=');
            if (eq) {
                *eq = '\0';
                if (ascii_strcasecmp_local(trim_ws(s), lpKeyName) == 0) {
                    char newline[1024];
                    snprintf(newline, sizeof(newline), "%s=%s", lpKeyName, lpString ? lpString : "");
                    free(lines[i]);
#if defined(_WIN32)
                    lines[i] = _strdup(newline);
#else
                    lines[i] = strdup(newline);
#endif
                    key_written = 1;
                    break;
                }
            }
        }
    }

    FILE* out = fopen(resolved, "wb");
    if (!out) {
        for (int i = 0; i < line_count; ++i) free(lines[i]);
        return FALSE;
    }
    for (int i = 0; i < line_count; ++i) {
        if (sec_found && !key_written && i == sec_end_idx && lpString) {
            fprintf(out, "%s=%s\r\n", lpKeyName, lpString);
            key_written = 1;
        }
        fprintf(out, "%s\r\n", lines[i]);
        free(lines[i]);
    }
    if (!sec_found && lpString) {
        fprintf(out, "[%s]\r\n%s=%s\r\n", lpAppName, lpKeyName, lpString);
    } else if (sec_found && !key_written && lpString) {
        fprintf(out, "%s=%s\r\n", lpKeyName, lpString);
    }
    fclose(out);
    vfs_dir_cache_invalidate_parent(resolved);
    vfs_lock();
    ini_cache_invalidate_all_locked();
    vfs_unlock();
    return TRUE;
}

void skyrecom_vfs_get_io_stats(uint64_t* out_read_calls, uint64_t* out_read_bytes) {
    if (out_read_calls) *out_read_calls = __atomic_load_n(&s_vfs_read_calls, __ATOMIC_RELAXED);
    if (out_read_bytes) *out_read_bytes = __atomic_load_n(&s_vfs_read_bytes, __ATOMIC_RELAXED);
}
