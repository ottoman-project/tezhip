// Tezhip's sample gate: what the Direct3D 10 tutorials take of D3DX10, a separate SDK library Tezhip does not
// provide. Test tooling alone (d3dx10.cpp):
// - D3DX10CreateEffectFromFile: the file compiled by vkd3d's compiler (fx_4_0, as d3dcompiler 39 does, the version
//   the June 2010 SDK's D3DX10 used), then Tezhip's D3D10CreateEffectFromMemory;
// - D3DX10CreateShaderResourceViewFromFile: a DDS of 32-bit RGB(A) pixels, its first level alone, as the D3D11
//   gate's Tutorial07 loads it (D3DX10 would make a mip chain; one level keeps the gate's check to level 0);
// - the math the tutorials call: D3DXVECTOR2 to 4 (with D3DX's conversions from FLOAT pointers and their arithmetic),
//   D3DXMATRIX (row-major, row vectors), D3DXMatrixIdentity, RotationY and Z, Translation, Scaling, Multiply (and *),
//   LookAtLH, PerspectiveFovLH, D3DXVec3Transform, D3DX_PI.
#pragma once
#include <d3d10.h>
#include <cmath>

#define D3DX_PI ((FLOAT)3.141592654f)

struct ID3DX10ThreadPump;
struct D3DX10_IMAGE_LOAD_INFO;

struct D3DXVECTOR2 {
    FLOAT x, y;
    D3DXVECTOR2() = default;
    D3DXVECTOR2(FLOAT x_, FLOAT y_) : x(x_), y(y_) {}
    D3DXVECTOR2(const FLOAT *v) : x(v[0]), y(v[1]) {}
    operator FLOAT *() { return &x; }
    operator const FLOAT *() const { return &x; }
};
struct D3DXVECTOR4;
struct D3DXVECTOR3 {
    FLOAT x, y, z;
    D3DXVECTOR3() = default;
    D3DXVECTOR3(FLOAT x_, FLOAT y_, FLOAT z_) : x(x_), y(y_), z(z_) {}
    D3DXVECTOR3(const FLOAT *v) : x(v[0]), y(v[1]), z(v[2]) {}
    // A D3DXVECTOR4's first three components: what MSVC reaches through its FLOAT pointer in one copy-initialization
    // (Tutorial06's `D3DXVECTOR3 vLightPos = vLightDirs[m] * 5.0f`), which C++ allows one user conversion for.
    D3DXVECTOR3(const D3DXVECTOR4 &v);
    D3DXVECTOR3 operator*(FLOAT f) const { return D3DXVECTOR3(x * f, y * f, z * f); }
    D3DXVECTOR3 operator+(const D3DXVECTOR3 &v) const { return D3DXVECTOR3(x + v.x, y + v.y, z + v.z); }
    D3DXVECTOR3 operator-(const D3DXVECTOR3 &v) const { return D3DXVECTOR3(x - v.x, y - v.y, z - v.z); }
    operator FLOAT *() { return &x; }
    operator const FLOAT *() const { return &x; }
};
struct D3DXVECTOR4 {
    FLOAT x, y, z, w;
    D3DXVECTOR4() = default;
    D3DXVECTOR4(FLOAT x_, FLOAT y_, FLOAT z_, FLOAT w_) : x(x_), y(y_), z(z_), w(w_) {}
    D3DXVECTOR4(const FLOAT *v) : x(v[0]), y(v[1]), z(v[2]), w(v[3]) {}
    D3DXVECTOR4 operator*(FLOAT f) const { return D3DXVECTOR4(x * f, y * f, z * f, w * f); }
    D3DXVECTOR4 operator+(const D3DXVECTOR4 &v) const { return D3DXVECTOR4(x + v.x, y + v.y, z + v.z, w + v.w); }
    D3DXVECTOR4 operator-(const D3DXVECTOR4 &v) const { return D3DXVECTOR4(x - v.x, y - v.y, z - v.z, w - v.w); }
    operator FLOAT *() { return &x; }
    operator const FLOAT *() const { return &x; }
};
typedef D3DXVECTOR4 D3DXCOLOR;
inline D3DXVECTOR3::D3DXVECTOR3(const D3DXVECTOR4 &v) : x(v.x), y(v.y), z(v.z) {}

struct D3DXMATRIX {
    union {
        struct {
            FLOAT _11, _12, _13, _14, _21, _22, _23, _24, _31, _32, _33, _34, _41, _42, _43, _44;
        };
        FLOAT m[4][4];
    };
    D3DXMATRIX() = default;
    operator FLOAT *() { return &_11; }
    operator const FLOAT *() const { return &_11; }
    D3DXMATRIX operator*(const D3DXMATRIX &b) const {
        D3DXMATRIX r;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                r.m[i][j] = m[i][0] * b.m[0][j] + m[i][1] * b.m[1][j] + m[i][2] * b.m[2][j] + m[i][3] * b.m[3][j];
        return r;
    }
};

inline D3DXMATRIX *D3DXMatrixIdentity(D3DXMATRIX *out) {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out->m[i][j] = i == j ? 1.0f : 0.0f;
    return out;
}
inline D3DXMATRIX *D3DXMatrixMultiply(D3DXMATRIX *out, const D3DXMATRIX *a, const D3DXMATRIX *b) {
    *out = *a * *b;
    return out;
}
inline D3DXMATRIX *D3DXMatrixRotationY(D3DXMATRIX *out, FLOAT angle) {
    D3DXMatrixIdentity(out);
    out->_11 = cosf(angle); out->_13 = -sinf(angle);
    out->_31 = sinf(angle); out->_33 = cosf(angle);
    return out;
}
inline D3DXMATRIX *D3DXMatrixRotationZ(D3DXMATRIX *out, FLOAT angle) {
    D3DXMatrixIdentity(out);
    out->_11 = cosf(angle); out->_12 = sinf(angle);
    out->_21 = -sinf(angle); out->_22 = cosf(angle);
    return out;
}
inline D3DXMATRIX *D3DXMatrixTranslation(D3DXMATRIX *out, FLOAT x, FLOAT y, FLOAT z) {
    D3DXMatrixIdentity(out);
    out->_41 = x; out->_42 = y; out->_43 = z;
    return out;
}
inline D3DXMATRIX *D3DXMatrixScaling(D3DXMATRIX *out, FLOAT x, FLOAT y, FLOAT z) {
    D3DXMatrixIdentity(out);
    out->_11 = x; out->_22 = y; out->_33 = z;
    return out;
}
inline D3DXMATRIX *D3DXMatrixLookAtLH(D3DXMATRIX *out, const D3DXVECTOR3 *eye, const D3DXVECTOR3 *at, const D3DXVECTOR3 *up) {
    auto normalize = [](D3DXVECTOR3 v) {
        FLOAT l = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
        return l > 0 ? D3DXVECTOR3(v.x / l, v.y / l, v.z / l) : v;
    };
    auto cross = [](D3DXVECTOR3 a, D3DXVECTOR3 b) { return D3DXVECTOR3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); };
    auto dot = [](D3DXVECTOR3 a, D3DXVECTOR3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    D3DXVECTOR3 z = normalize(D3DXVECTOR3(at->x - eye->x, at->y - eye->y, at->z - eye->z));
    D3DXVECTOR3 x = normalize(cross(*up, z));
    D3DXVECTOR3 y = cross(z, x);
    out->_11 = x.x; out->_12 = y.x; out->_13 = z.x; out->_14 = 0;
    out->_21 = x.y; out->_22 = y.y; out->_23 = z.y; out->_24 = 0;
    out->_31 = x.z; out->_32 = y.z; out->_33 = z.z; out->_34 = 0;
    out->_41 = -dot(x, *eye); out->_42 = -dot(y, *eye); out->_43 = -dot(z, *eye); out->_44 = 1;
    return out;
}
inline D3DXMATRIX *D3DXMatrixPerspectiveFovLH(D3DXMATRIX *out, FLOAT fovy, FLOAT aspect, FLOAT zn, FLOAT zf) {
    FLOAT y = 1.0f / tanf(fovy / 2), x = y / aspect;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out->m[i][j] = 0;
    out->_11 = x; out->_22 = y; out->_33 = zf / (zf - zn); out->_34 = 1; out->_43 = -zn * zf / (zf - zn);
    return out;
}
inline D3DXVECTOR4 *D3DXVec3Transform(D3DXVECTOR4 *out, const D3DXVECTOR3 *v, const D3DXMATRIX *m) {
    D3DXVECTOR4 r;
    r.x = v->x * m->_11 + v->y * m->_21 + v->z * m->_31 + m->_41;
    r.y = v->x * m->_12 + v->y * m->_22 + v->z * m->_32 + m->_42;
    r.z = v->x * m->_13 + v->y * m->_23 + v->z * m->_33 + m->_43;
    r.w = v->x * m->_14 + v->y * m->_24 + v->z * m->_34 + m->_44;
    *out = r;
    return out;
}

HRESULT D3DX10CreateEffectFromFile(const WCHAR *file, const D3D10_SHADER_MACRO *defines, ID3D10Include *include, const char *profile,
    UINT hlsl_flags, UINT fx_flags, ID3D10Device *device, ID3D10EffectPool *pool, ID3DX10ThreadPump *pump, ID3D10Effect **effect,
    ID3D10Blob **errors, HRESULT *result);
HRESULT D3DX10CreateShaderResourceViewFromFile(ID3D10Device *device, const WCHAR *file, D3DX10_IMAGE_LOAD_INFO *info,
    ID3DX10ThreadPump *pump, ID3D10ShaderResourceView **view, HRESULT *result);
