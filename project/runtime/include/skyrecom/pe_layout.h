#ifndef SKYRECOM_PE_LAYOUT_H
#define SKYRECOM_PE_LAYOUT_H

#include <stdint.h>

#define SKYRECOM_PE_IMAGE_BASE        0x00400000u
#define SKYRECOM_PE_SIZE_OF_IMAGE     0x01988000u
#define SKYRECOM_PE_ENTRYPOINT_RVA    0x00B568A1u
#define SKYRECOM_PE_ENTRYPOINT_VA     0x00F568A1u
#define SKYRECOM_PE_SECTION_ALIGNMENT 0x00001000u

#define SKYRECOM_TLS_START_VA         0x01BC2000u
#define SKYRECOM_TLS_END_VA           0x01BC4600u
#define SKYRECOM_TLS_INDEX_VA         0x01BBEB54u
#define SKYRECOM_TLS_CALLBACKS_VA     0x01076AC4u

typedef struct {
    const char* name;
    uint32_t rva;
    uint32_t va;
    uint32_t virtual_size;
    uint32_t raw_size;
    uint32_t raw_offset;
    uint32_t is_writable;
    uint32_t is_executable;
} skyrecom_pe_section_t;

#define SKYRECOM_PE_NUM_SECTIONS 6

extern const skyrecom_pe_section_t g_skyrecom_pe_sections[SKYRECOM_PE_NUM_SECTIONS];

/* Load the entire PE data sections into guest memory space */
int skyrecom_pe_load_image(const char* pe_file_path);

#endif /* SKYRECOM_PE_LAYOUT_H */
