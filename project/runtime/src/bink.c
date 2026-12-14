#include "skyrecom/bink.h"
#include "skyrecom/memory.h"
#include "skyrecom/vfs.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/cpu_context.h"
#include "skyrecom/win32_imports.h"
#include "skyrecom/audio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <dlfcn.h>
#include <sys/stat.h>
#else
#include <sys/stat.h>
#endif

static int s_bink_dll_available = 0;
static int s_bink_user_skip = 0;
static int s_bink_aot_loaded = 0;
static int s_bink_pe_mapped = 0;
static int s_has_provider = 0;
static skyrecom_bink_aot_provider_t s_provider;
#if !defined(_WIN32)
static void* s_bink_aot_dl = NULL;
#endif

void skyrecom_bink_reset(void) {
    s_bink_dll_available = 0;
    s_bink_user_skip = 0;
    s_bink_aot_loaded = 0;
    s_has_provider = 0;
    memset(&s_provider, 0, sizeof(s_provider));
}

void skyrecom_bink_set_dll_available(int available) {
    s_bink_dll_available = available ? 1 : 0;
}

void skyrecom_bink_set_user_skip(int skip) {
    s_bink_user_skip = skip ? 1 : 0;
}

int skyrecom_bink_get_user_skip(void) {
    return s_bink_user_skip;
}

int skyrecom_bink_is_aot_active(void) {
    return (s_bink_dll_available && s_bink_aot_loaded && !s_bink_user_skip) ? 1 : 0;
}

const char* skyrecom_bink_status_string(void) {
    if (s_bink_user_skip) return "SKIPPED_USER_TOGGLE";
    if (!s_bink_dll_available) return "SKIPPED_NO_DLL";
    if (s_bink_aot_loaded || s_has_provider) return "AOT_READY";
    return "SKIPPED_NO_DLL";
}

void skyrecom_bink_register_aot_provider(const skyrecom_bink_aot_provider_t* provider) {
    if (!provider || !provider->open_fn) {
        s_has_provider = 0;
        memset(&s_provider, 0, sizeof(s_provider));
        return;
    }
    s_provider = *provider;
    s_has_provider = 1;
}

int skyrecom_bink_dll_exists_in_root(const char* game_root) {
    if (!game_root || !*game_root) return 0;
    char path[640];
    snprintf(path, sizeof(path), "%s/binkw32.dll", game_root);
    struct stat st;
    if (stat(path, &st) == 0 && st.st_size >= 4096) return 1;
    snprintf(path, sizeof(path), "%s/BINKW32.DLL", game_root);
    if (stat(path, &st) == 0 && st.st_size >= 4096) return 1;
    return 0;
}

static DWORD bink_sec_protect(uint32_t chars) {
    int is_w = (chars & 0x80000000u) ? 1 : 0;
    int is_x = (chars & 0x20000000u) ? 1 : 0;
    if (is_w && is_x) return PAGE_EXECUTE_READWRITE;
    if (is_w)         return PAGE_READWRITE;
    if (is_x)         return PAGE_EXECUTE_READ;
    return PAGE_READONLY;
}

static void bink_invoke_dllmain_attach(void) {
    recomp_func_t dllmain = recomp_lookup(SKYRECOM_BINK_ENTRYPOINT_VA);
    if (!dllmain) return;
#if defined(__aarch64__) && !defined(_WIN32)
    uint32_t args[3] = { SKYRECOM_BINK_IMAGE_BASE, 1u /* DLL_PROCESS_ATTACH */, 0u };
    uint32_t ok = 0u;
    skyrecom_aot_invoke_stdcall_safe(dllmain, SKYRECOM_BINK_ENTRYPOINT_VA, 0u, 0xDEAD0000u, 3u, args, &ok);
    fprintf(stderr, "[BINK] DllMain(DLL_PROCESS_ATTACH) returned %u\n", ok);
#else
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    if (!ctx || SKYRECOM_REG_ESP(ctx) < 0x10000u) return;

    /* Save caller GPRs & push stdcall DllMain(0x10000000, DLL_PROCESS_ATTACH=1, 0) */
    uint32_t saved_eax = SKYRECOM_REG_EAX(ctx), saved_ecx = SKYRECOM_REG_ECX(ctx), saved_edx = SKYRECOM_REG_EDX(ctx);
    uint32_t saved_ebx = SKYRECOM_REG_EBX(ctx), saved_esi = SKYRECOM_REG_ESI(ctx), saved_edi = SKYRECOM_REG_EDI(ctx);
    uint32_t saved_ebp = ctx->r_ebp, saved_esp = SKYRECOM_REG_ESP(ctx);
    uint32_t saved_cur = ctx->cur_func;

    uint32_t frame = saved_esp - 16u;
    uint32_t* st = (uint32_t*)guest_to_host_checked(frame, 16u, 1);
    if (!st) return;
    st[0] = 0xDEAD0000u;                /* RECOMP_RETADDR */
    st[1] = SKYRECOM_BINK_IMAGE_BASE;   /* hinstDLL */
    st[2] = 1u;                         /* DLL_PROCESS_ATTACH */
    st[3] = 0u;                         /* lpvReserved */
    SKYRECOM_REG_ESP(ctx) = frame;

    skyrecom_aot_invoke_pinned(dllmain);
    uint32_t ok = SKYRECOM_REG_EAX(ctx);
    fprintf(stderr, "[BINK] DllMain(DLL_PROCESS_ATTACH) returned %u\n", ok);

    SKYRECOM_REG_EAX(ctx) = saved_eax; SKYRECOM_REG_ECX(ctx) = saved_ecx; SKYRECOM_REG_EDX(ctx) = saved_edx;
    SKYRECOM_REG_EBX(ctx) = saved_ebx; SKYRECOM_REG_ESI(ctx) = saved_esi; SKYRECOM_REG_EDI(ctx) = saved_edi;
    ctx->r_ebp = saved_ebp; SKYRECOM_REG_ESP(ctx) = saved_esp;
    ctx->cur_func = saved_cur;
#endif
}

int skyrecom_bink_load_runtime_dll(const char* game_root, int user_skip) {
    skyrecom_bink_unload_runtime_dll();
    s_bink_user_skip = user_skip ? 1 : 0;

    if (s_bink_user_skip) {
        s_bink_dll_available = skyrecom_bink_dll_exists_in_root(game_root);
        s_bink_aot_loaded = 0;
        fprintf(stderr, "[BINK] Auto-skip ativado no Launcher — pulando reproducao de videos Bink\n");
        return 0;
    }

    if (!game_root || !*game_root) {
        s_bink_dll_available = 0;
        s_bink_aot_loaded = 0;
        fprintf(stderr, "[BINK] binkw32.dll ausente em GAME_ROOT — ativando auto-skip\n");
        return 0;
    }

    char dll_path[640];
    snprintf(dll_path, sizeof(dll_path), "%s/binkw32.dll", game_root);
    FILE* fp = fopen(dll_path, "rb");
    if (!fp) {
        snprintf(dll_path, sizeof(dll_path), "%s/BINKW32.DLL", game_root);
        fp = fopen(dll_path, "rb");
    }
    if (!fp) {
        s_bink_dll_available = 0;
        s_bink_aot_loaded = 0;
        fprintf(stderr, "[BINK] binkw32.dll ausente em GAME_ROOT — ativando auto-skip\n");
        return 0;
    }

    uint8_t hdr[0x1000];
    size_t nread = fread(hdr, 1, sizeof(hdr), fp);
    if (nread < 0x200 || hdr[0] != 'M' || hdr[1] != 'Z') {
        fclose(fp);
        fprintf(stderr, "[BINK] binkw32.dll invalida (MZ) — ativando auto-skip\n");
        return -1;
    }
    uint32_t e_lfanew = *(const uint32_t*)(hdr + 0x3Cu);
    if (e_lfanew + 0x60u > nread || memcmp(hdr + e_lfanew, "PE\0\0", 4) != 0) {
        fclose(fp);
        fprintf(stderr, "[BINK] binkw32.dll invalida (PE) — ativando auto-skip\n");
        return -1;
    }
    uint16_t num_sec = *(const uint16_t*)(hdr + e_lfanew + 6u);
    uint16_t opt_sz  = *(const uint16_t*)(hdr + e_lfanew + 20u);
    uint32_t img_base = *(const uint32_t*)(hdr + e_lfanew + 24u + 28u);
    uint32_t img_size = *(const uint32_t*)(hdr + e_lfanew + 24u + 56u);
    if (img_base != SKYRECOM_BINK_IMAGE_BASE || img_size > 0x00100000u || num_sec == 0u || num_sec > 32u) {
        fclose(fp);
        fprintf(stderr, "[BINK] binkw32.dll layout inesperado (base=0x%08X size=0x%08X) — ativando auto-skip\n",
                img_base, img_size);
        return -1;
    }

    uint32_t mapped_va = skyrecom_virtual_alloc(
        SKYRECOM_BINK_IMAGE_BASE,
        img_size,
        MEM_RESERVE | MEM_COMMIT,
        PAGE_READWRITE
    );
    if (mapped_va != SKYRECOM_BINK_IMAGE_BASE) {
        fclose(fp);
        fprintf(stderr, "[BINK] Falha ao mapear 0x%08X (size=0x%08X) — ativando auto-skip\n",
                SKYRECOM_BINK_IMAGE_BASE, img_size);
        return -1;
    }
    s_bink_pe_mapped = 1;

    uint8_t* base_host = (uint8_t*)guest_to_host(SKYRECOM_BINK_IMAGE_BASE);
    memset(base_host, 0, img_size);
    memcpy(base_host, hdr, 0x1000u < img_size ? 0x1000u : img_size);

    uint32_t sec_off = e_lfanew + 24u + (uint32_t)opt_sz;
    typedef struct { uint32_t va; uint32_t span; DWORD prot; } bsec_t;
    bsec_t secs[32];
    for (uint16_t i = 0; i < num_sec; ++i) {
        const uint8_t* sh = hdr + sec_off + (uint32_t)i * 40u;
        uint32_t vsize    = *(const uint32_t*)(sh + 8u);
        uint32_t rva      = *(const uint32_t*)(sh + 12u);
        uint32_t raw_size = *(const uint32_t*)(sh + 16u);
        uint32_t raw_ptr  = *(const uint32_t*)(sh + 20u);
        uint32_t chars    = *(const uint32_t*)(sh + 36u);
        uint32_t span     = vsize > raw_size ? vsize : raw_size;
        if ((uint64_t)rva + span > img_size) {
            fclose(fp);
            skyrecom_bink_unload_runtime_dll();
            fprintf(stderr, "[BINK] Secao excede imagem binkw32.dll — ativando auto-skip\n");
            return -1;
        }
        if (raw_size > 0u) {
            if (fseek(fp, (long)raw_ptr, SEEK_SET) != 0 ||
                fread(base_host + rva, 1, raw_size, fp) != raw_size) {
                fclose(fp);
                skyrecom_bink_unload_runtime_dll();
                fprintf(stderr, "[BINK] Erro ao ler secao de binkw32.dll — ativando auto-skip\n");
                return -1;
            }
        }
        secs[i].va   = SKYRECOM_BINK_IMAGE_BASE + rva;
        secs[i].span = span;
        secs[i].prot = bink_sec_protect(chars);
    }
    fclose(fp);

    /* Bind binkw32.dll's own PE IAT (103 imports: KERNEL32/WINMM/USER32/GDI32/ole32) BEFORE locking .rdata */
    int bound_iat = skyrecom_bind_dll_iat(SKYRECOM_BINK_IMAGE_BASE);

    /* Enforce strict per-section memory protections (NO blanket RWX) */
    DWORD old_p = 0;
    skyrecom_virtual_protect(SKYRECOM_BINK_IMAGE_BASE, 0x1000u, PAGE_READONLY, &old_p);
    for (uint16_t i = 0; i < num_sec; ++i) {
        if (secs[i].span > 0u) {
            skyrecom_virtual_protect(secs[i].va, secs[i].span, secs[i].prot, &old_p);
        }
    }

    s_bink_dll_available = 1;

#if !defined(_WIN32)
    /* Dynamically load clean-room AOT code library libskyrecom_bink_aot.so */
    s_bink_aot_dl = dlopen("libskyrecom_bink_aot.so", RTLD_NOW | RTLD_LOCAL);
    if (!s_bink_aot_dl) {
        fprintf(stderr, "[BINK] dlopen(libskyrecom_bink_aot.so) falhou (%s) — ativando auto-skip\n",
                dlerror());
        skyrecom_bink_unload_runtime_dll();
        return -1;
    }
    typedef int (*bind_fn_t)(void);
    bind_fn_t bind_fn = (bind_fn_t)dlsym(s_bink_aot_dl, "skyrecom_bink_aot_bind_module");
    if (!bind_fn) {
        fprintf(stderr, "[BINK] skyrecom_bink_aot_bind_module ausente — ativando auto-skip\n");
        skyrecom_bink_unload_runtime_dll();
        return -1;
    }
    int reg_funcs = bind_fn();
    if (reg_funcs <= 0) {
        fprintf(stderr, "[BINK] Falha ao registrar funcoes AOT Bink (rc=%d) — ativando auto-skip\n", reg_funcs);
        skyrecom_bink_unload_runtime_dll();
        return -1;
    }
    s_bink_aot_loaded = 1;
    fprintf(stderr, "[BINK] binkw32.dll carregada em runtime (base=0x%08X size=0x%08X sec=%u iat=%d aot_funcs=%d) — BINK-AOT ATIVO!\n",
            SKYRECOM_BINK_IMAGE_BASE, img_size, num_sec, bound_iat, reg_funcs);
    bink_invoke_dllmain_attach();
    return 1;
#else
    /* Host Windows unit-test build: PE mapped & IAT bound; AOT .so is Android ARM64 */
    fprintf(stderr, "[BINK] Host PE load ok (base=0x%08X size=0x%08X sec=%u iat=%d)\n",
            SKYRECOM_BINK_IMAGE_BASE, img_size, num_sec, bound_iat);
    return 1;
#endif
}

void skyrecom_bink_unload_runtime_dll(void) {
    skyrecom_waveout_shutdown_all();
    s_bink_aot_loaded = 0;
#if !defined(_WIN32)
    if (s_bink_aot_dl) {
        dlclose(s_bink_aot_dl);
        s_bink_aot_dl = NULL;
    }
#endif
    if (s_bink_pe_mapped) {
        skyrecom_virtual_free(SKYRECOM_BINK_IMAGE_BASE, 0u, MEM_RELEASE);
        s_bink_pe_mapped = 0;
    }
}

skyrecom_bink_status_t skyrecom_bink_check_availability(const char* guest_bik_path) {
    if (s_bink_user_skip) {
        return SKYRECOM_BINK_SKIPPED_USER_TOGGLE;
    }
    if (!s_bink_dll_available || (!s_has_provider && !s_bink_aot_loaded)) {
        return SKYRECOM_BINK_SKIPPED_NO_DLL;
    }
    if (!guest_bik_path || !*guest_bik_path) {
        return SKYRECOM_BINK_SKIPPED_MISSING_FILE;
    }
    DWORD attrs = skyrecom_get_file_attributes_a(guest_bik_path);
    if (attrs == 0xFFFFFFFFu || (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        return SKYRECOM_BINK_SKIPPED_MISSING_FILE;
    }
    return SKYRECOM_BINK_AOT_READY;
}

int skyrecom_bink_sync_intro_ini(const char* guest_ini_path, char* out_prev_seq, size_t out_cap) {
    if (out_prev_seq && out_cap > 0) out_prev_seq[0] = '\0';
    if (!guest_ini_path || !*guest_ini_path) return -1;

    char prev[256] = {0};
    skyrecom_get_private_profile_string_a("General", "sIntroSequence", "", prev, (uint32_t)sizeof(prev), guest_ini_path);
    if (out_prev_seq && out_cap > 0) {
        strncpy(out_prev_seq, prev, out_cap - 1);
        out_prev_seq[out_cap - 1] = '\0';
    }

    int can_play = (s_bink_dll_available && (s_has_provider || s_bink_aot_loaded) && !s_bink_user_skip);
    if (!can_play) {
        if (prev[0] != '\0') {
            skyrecom_write_private_profile_string_a("General", "sIntroSequence", "", guest_ini_path);
        }
        return 1; /* Skipped cleanly */
    }
    if (prev[0] == '\0') {
        skyrecom_write_private_profile_string_a("General", "sIntroSequence", "BGS_Logo.bik", guest_ini_path);
    }
    return 0; /* Bink AOT active; preserve/restore sIntroSequence */
}

uint32_t skyrecom_bink_open(uint32_t name_va, uint32_t flags) {
    const char* name = name_va ? (const char*)guest_to_host(name_va) : NULL;
    skyrecom_bink_status_t st = skyrecom_bink_check_availability(name);
    if (st != SKYRECOM_BINK_AOT_READY) {
        fprintf(stderr, "[SKYRECOM:BINK] BinkOpen('%s') skipped cleanly (status=%d)\n",
                name ? name : "", (int)st);
        return 0u;
    }
    if (s_has_provider && s_provider.open_fn) {
        return s_provider.open_fn(name, flags);
    }
    return 0u;
}

uint32_t skyrecom_bink_open_directsound(uint32_t param) {
    (void)param;
    return 0u;
}

void skyrecom_bink_next_frame(uint32_t hbink) {
    if (s_has_provider && s_provider.next_frame_fn && hbink) s_provider.next_frame_fn(hbink);
}

uint32_t skyrecom_bink_wait(uint32_t hbink) {
    if (s_has_provider && s_provider.wait_fn && hbink) return s_provider.wait_fn(hbink);
    return 0u;
}

uint32_t skyrecom_bink_pause(uint32_t hbink, uint32_t pause_val) {
    if (s_has_provider && s_provider.pause_fn && hbink) return s_provider.pause_fn(hbink, pause_val);
    return 0u;
}

uint32_t skyrecom_bink_set_sound_system(uint32_t open_fn, uint32_t param) {
    (void)open_fn; (void)param;
    return (s_bink_dll_available && (s_has_provider || s_bink_aot_loaded) && !s_bink_user_skip) ? 1u : 0u;
}

uint32_t skyrecom_bink_do_frame(uint32_t hbink) {
    if (s_has_provider && s_provider.do_frame_fn && hbink) return s_provider.do_frame_fn(hbink);
    return 0u;
}

uint32_t skyrecom_bink_copy_to_buffer_rect(uint32_t hbink, uint32_t buf_va, int32_t pitch,
                                            uint32_t dest_h, uint32_t dest_x, uint32_t dest_y,
                                            uint32_t src_x, uint32_t src_y,
                                            uint32_t src_w, uint32_t src_h, uint32_t flags) {
    if (s_has_provider && s_provider.copy_to_buffer_rect_fn && hbink) {
        return s_provider.copy_to_buffer_rect_fn(hbink, buf_va, pitch, dest_h, dest_x, dest_y,
                                                  src_x, src_y, src_w, src_h, flags);
    }
    return 1u; /* Non-zero means skipped/no-op in BinkCopyToBufferRect */
}

void skyrecom_bink_close(uint32_t hbink) {
    if (s_has_provider && s_provider.close_fn && hbink) s_provider.close_fn(hbink);
}
