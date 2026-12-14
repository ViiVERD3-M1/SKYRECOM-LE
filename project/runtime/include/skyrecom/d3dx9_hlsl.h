#ifndef SKYRECOM_D3DX9_HLSL_H
#define SKYRECOM_D3DX9_HLSL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Independent HLSL -> Direct3D 9 Shader Model 1.1/2.0/3.0 bytecode compiler
 * for SKYRECOM LE's D3DX9_42 D3DXCompileShader bridge.
 *
 * Returns 0 on success and allocates *out_bytecode (caller frees with free()).
 * On failure, returns non-zero and writes a human-readable diagnostic into err_buf.
 */
int skyrecom_d3dx9_compile_hlsl(const char* src,
                                size_t src_len,
                                const char* entry_point,
                                const char* profile,
                                uint32_t** out_bytecode,
                                size_t* out_byte_size,
                                char* err_buf,
                                size_t err_cap);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_D3DX9_HLSL_H */
