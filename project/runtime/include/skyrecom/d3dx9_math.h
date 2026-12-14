#ifndef SKYRECOM_D3DX9_MATH_H
#define SKYRECOM_D3DX9_MATH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float x, y, z;
} SKYRECOM_D3DXVECTOR3;

typedef struct {
    float a, b, c, d;
} SKYRECOM_D3DXPLANE;

typedef struct {
    float m[4][4];
} SKYRECOM_D3DXMATRIX;

/* Host-callable deterministic D3DX9 math helpers */
void skyrecom_d3dx_vec3_transform_coord(SKYRECOM_D3DXVECTOR3* out, const SKYRECOM_D3DXVECTOR3* v, const SKYRECOM_D3DXMATRIX* m);
void skyrecom_d3dx_vec3_transform_normal(SKYRECOM_D3DXVECTOR3* out, const SKYRECOM_D3DXVECTOR3* v, const SKYRECOM_D3DXMATRIX* m);
void skyrecom_d3dx_vec3_normalize(SKYRECOM_D3DXVECTOR3* out, const SKYRECOM_D3DXVECTOR3* v);
void skyrecom_d3dx_matrix_multiply(SKYRECOM_D3DXMATRIX* out, const SKYRECOM_D3DXMATRIX* m1, const SKYRECOM_D3DXMATRIX* m2);
void skyrecom_d3dx_matrix_multiply_transpose(SKYRECOM_D3DXMATRIX* out, const SKYRECOM_D3DXMATRIX* m1, const SKYRECOM_D3DXMATRIX* m2);
void skyrecom_d3dx_matrix_transpose(SKYRECOM_D3DXMATRIX* out, const SKYRECOM_D3DXMATRIX* m);
int  skyrecom_d3dx_matrix_inverse(SKYRECOM_D3DXMATRIX* out, float* out_det, const SKYRECOM_D3DXMATRIX* m);
void skyrecom_d3dx_plane_normalize(SKYRECOM_D3DXPLANE* out, const SKYRECOM_D3DXPLANE* p);
void skyrecom_d3dx_plane_transform(SKYRECOM_D3DXPLANE* out, const SKYRECOM_D3DXPLANE* p, const SKYRECOM_D3DXMATRIX* m);

/* Guest Win32 x86 __stdcall IAT bridges (d3dx9_42.dll) */
void bridge_D3DXVec3TransformCoord(void);
void bridge_D3DXVec3TransformNormal(void);
void bridge_D3DXVec3Normalize(void);
void bridge_D3DXMatrixMultiplyTranspose(void);
void bridge_D3DXMatrixInverse(void);
void bridge_D3DXMatrixTranspose(void);
void bridge_D3DXPlaneNormalize(void);
void bridge_D3DXPlaneTransform(void);
void bridge_D3DXMatrixMultiply(void);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_D3DX9_MATH_H */
