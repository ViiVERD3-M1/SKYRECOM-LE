#include "skyrecom/pe_layout.h"
#include "skyrecom/memory.h"
#include "skyrecom/win32_imports.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const skyrecom_pe_section_t g_skyrecom_pe_sections[SKYRECOM_PE_NUM_SECTIONS] = {
    { ".text",  0x00001000u, 0x00401000u, 13013786u, 13014016u, 0x00000400u, 0, 1 },
    { ".rdata", 0x00C6B000u, 0x0106B000u,  1898222u,  1898496u, 0x00C69800u, 0, 0 },
    { ".data",  0x00E3B000u, 0x0123B000u,  9987228u,   685568u, 0x00E39000u, 1, 0 },
    { ".tls",   0x017C2000u, 0x01BC2000u,     9729u,    10240u, 0x00EE0600u, 1, 0 },
    { ".rsrc",  0x017C5000u, 0x01BC5000u,   752448u,   752640u, 0x00EE2E00u, 0, 0 },
    { ".reloc", 0x0187D000u, 0x01C7D000u,  1093314u,  1093632u, 0x00F9AA00u, 0, 0 }
};

static DWORD section_target_protect(const skyrecom_pe_section_t* sec) {
    if (sec->is_writable && sec->is_executable) return PAGE_EXECUTE_READWRITE;
    if (sec->is_writable)                       return PAGE_READWRITE;
    if (sec->is_executable)                     return PAGE_EXECUTE_READ;
    return PAGE_READONLY;
}

int skyrecom_pe_load_image(const char* pe_file_path) {
    if (!pe_file_path || !*pe_file_path) return -1;

    if (g_mem_base == 0) {
        if (skyrecom_memory_init() != 0) {
            fprintf(stderr, "[SKYRECOM:PE] Error: Failed to initialize guest memory space.\n");
            return -1;
        }
    }

    /* 1. Commit PE image initially as PAGE_READWRITE (NOT RWX!) for section loading */
    uint32_t allocated_base = skyrecom_virtual_alloc(
        SKYRECOM_PE_IMAGE_BASE,
        SKYRECOM_PE_SIZE_OF_IMAGE,
        MEM_RESERVE | MEM_COMMIT,
        PAGE_READWRITE
    );

    if (allocated_base != SKYRECOM_PE_IMAGE_BASE) {
        fprintf(stderr, "[SKYRECOM:PE] Error: Failed to commit PE image space at 0x%08X\n", SKYRECOM_PE_IMAGE_BASE);
        return -1;
    }

    /* 2. Open PE binary file */
    FILE* fp = fopen(pe_file_path, "rb");
    if (!fp) {
        fprintf(stderr, "[SKYRECOM:PE] Error: Could not open PE binary '%s'\n", pe_file_path);
        skyrecom_virtual_free(SKYRECOM_PE_IMAGE_BASE, 0, MEM_RELEASE);
        return -1;
    }

    /* 3. Read DOS + PE Headers (first 0x1000 bytes) into ImageBase */
    uint8_t* image_host = (uint8_t*)guest_to_host(SKYRECOM_PE_IMAGE_BASE);
    rewind(fp);
    size_t hdr_read = fread(image_host, 1, 0x1000, fp);
    if (hdr_read < 0x200) {
        fprintf(stderr, "[SKYRECOM:PE] Error: Truncated headers read (%zu bytes)\n", hdr_read);
        fclose(fp);
        skyrecom_virtual_free(SKYRECOM_PE_IMAGE_BASE, 0, MEM_RELEASE);
        return -1;
    }

    if (image_host[0] != 'M' || image_host[1] != 'Z') {
        fprintf(stderr, "[SKYRECOM:PE] Error: Invalid DOS header magic 'MZ'\n");
        fclose(fp);
        skyrecom_virtual_free(SKYRECOM_PE_IMAGE_BASE, 0, MEM_RELEASE);
        return -1;
    }

    uint32_t e_lfanew = *(uint32_t*)(image_host + 0x3C);
    if (e_lfanew + 4u > 0x1000u || memcmp(image_host + e_lfanew, "PE\0\0", 4) != 0) {
        fprintf(stderr, "[SKYRECOM:PE] Error: Invalid PE header signature at offset 0x%08X\n", e_lfanew);
        fclose(fp);
        skyrecom_virtual_free(SKYRECOM_PE_IMAGE_BASE, 0, MEM_RELEASE);
        return -1;
    }

    /* 4. Parse real IMAGE_SECTION_HEADER table from PE headers (never trust stale raw offsets!) */
    uint16_t num_sections = *(const uint16_t*)(image_host + e_lfanew + 6u);
    uint16_t opt_hdr_size = *(const uint16_t*)(image_host + e_lfanew + 20u);
    uint32_t sec_table_off = e_lfanew + 24u + (uint32_t)opt_hdr_size;
    if (num_sections == 0u || (uint64_t)sec_table_off + (uint64_t)num_sections * 40u > 0x1000u) {
        fprintf(stderr, "[SKYRECOM:PE] Error: Invalid PE section table (num=%u, off=0x%X)\n",
                num_sections, sec_table_off);
        fclose(fp);
        skyrecom_virtual_free(SKYRECOM_PE_IMAGE_BASE, 0, MEM_RELEASE);
        return -1;
    }

    typedef struct {
        uint32_t va;
        uint32_t vsize;
        uint32_t rsize;
        uint32_t prot;
    } loaded_sec_prot_t;
    loaded_sec_prot_t loaded_secs[32];
    if (num_sections > 32u) {
        fprintf(stderr, "[SKYRECOM:PE] Error: Too many PE sections (%u)\n", num_sections);
        fclose(fp);
        skyrecom_virtual_free(SKYRECOM_PE_IMAGE_BASE, 0, MEM_RELEASE);
        return -1;
    }

    for (uint16_t i = 0; i < num_sections; ++i) {
        const uint8_t* sh = image_host + sec_table_off + (uint32_t)i * 40u;
        char sec_name[9];
        memcpy(sec_name, sh, 8);
        sec_name[8] = '\0';
        uint32_t vsize    = *(const uint32_t*)(sh + 8u);
        uint32_t rva      = *(const uint32_t*)(sh + 12u);
        uint32_t raw_size = *(const uint32_t*)(sh + 16u);
        uint32_t raw_ptr  = *(const uint32_t*)(sh + 20u);
        uint32_t chars    = *(const uint32_t*)(sh + 36u);
        uint32_t sec_va   = SKYRECOM_PE_IMAGE_BASE + rva;
        uint32_t span     = vsize > raw_size ? vsize : raw_size;

        if (sec_va < SKYRECOM_PE_IMAGE_BASE ||
            (uint64_t)rva + span > SKYRECOM_PE_SIZE_OF_IMAGE) {
            fprintf(stderr, "[SKYRECOM:PE] Error: Section '%s' exceeds PE image bounds\n", sec_name);
            fclose(fp);
            skyrecom_virtual_free(SKYRECOM_PE_IMAGE_BASE, 0, MEM_RELEASE);
            return -1;
        }

        uint8_t* dest = (uint8_t*)guest_to_host(sec_va);
        if (raw_size > 0u) {
            if (fseek(fp, (long)raw_ptr, SEEK_SET) != 0) {
                fprintf(stderr, "[SKYRECOM:PE] Error: Failed to seek to section '%s' raw offset 0x%08X\n", sec_name, raw_ptr);
                fclose(fp);
                skyrecom_virtual_free(SKYRECOM_PE_IMAGE_BASE, 0, MEM_RELEASE);
                return -1;
            }
            size_t nread = fread(dest, 1, raw_size, fp);
            if (nread != raw_size) {
                fprintf(stderr, "[SKYRECOM:PE] Error: Section '%s' short read (%zu / %u)\n", sec_name, nread, raw_size);
                fclose(fp);
                skyrecom_virtual_free(SKYRECOM_PE_IMAGE_BASE, 0, MEM_RELEASE);
                return -1;
            }
        }
        if (vsize > raw_size) {
            memset(dest + raw_size, 0, vsize - raw_size);
        }

        skyrecom_pe_section_t tmp = {
            sec_name, rva, sec_va, vsize, raw_size, raw_ptr,
            (chars & 0x80000000u) ? 1u : 0u,
            (chars & 0x20000000u) ? 1u : 0u
        };
        loaded_secs[i].va    = sec_va;
        loaded_secs[i].vsize = vsize;
        loaded_secs[i].rsize = raw_size;
        loaded_secs[i].prot  = section_target_protect(&tmp);
    }

    /* 5. Initialize TLS Directory Index */
    uint32_t* tls_idx_ptr = (uint32_t*)guest_to_host(SKYRECOM_TLS_INDEX_VA);
    if (tls_idx_ptr) *tls_idx_ptr = 0u;

    /* 6. Bind all 266 IAT Slots BEFORE enforcing read-only protection on .rdata */
    skyrecom_bind_iat();

    /* 7. Enforce strict per-section memory protections (NO blanket RWX) */
    DWORD old_prot = 0;
    skyrecom_virtual_protect(SKYRECOM_PE_IMAGE_BASE, 0x1000u, PAGE_READONLY, &old_prot);
    for (uint16_t i = 0; i < num_sections; ++i) {
        uint32_t span = loaded_secs[i].vsize > loaded_secs[i].rsize ? loaded_secs[i].vsize : loaded_secs[i].rsize;
        skyrecom_virtual_protect(loaded_secs[i].va, span, loaded_secs[i].prot, &old_prot);
    }

    fclose(fp);
    fprintf(stderr, "[SKYRECOM:PE] PE Image loaded with per-section protections: base=0x%08X size=0x%08X sections=%d\n",
            SKYRECOM_PE_IMAGE_BASE, SKYRECOM_PE_SIZE_OF_IMAGE, SKYRECOM_PE_NUM_SECTIONS);
    return 0;
}
