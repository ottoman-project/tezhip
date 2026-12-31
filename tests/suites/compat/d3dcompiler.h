/* Tezhip's external test suites: <d3dcompiler.h>, vkd3d's (vkd3d-utils implements D3DCompile with
 * vkd3d-shader), over Tezhip's header for the D3D types it names. */
#ifndef TEZHIP_SUITES_D3DCOMPILER_H
#define TEZHIP_SUITES_D3DCOMPILER_H
#include "d3d11_4.h"
#define __vkd3d_d3dcommon_h__
#define __vkd3d_dxgibase_h__
#define __vkd3d_dxgiformat_h__
#include "vkd3d_d3dcompiler.h"
/* X13's reflection.c (Wine's d3dcompiler_43 test, built into d3d10's with D3D_COMPILER_VERSION 0) names D3D11's and
 * D3D12's reflection interfaces and descriptions, as Wine's <d3dcompiler.h> declares them; it reaches Direct3D 10's
 * through them. */
#ifdef TEZHIP_SUITES_REFLECTION
/* vkd3d's headers declare d3dcompiler_40's layouts below version 41 (the file sets 0); Wine's and Microsoft's declare
 * the current ones whatever the version. */
#pragma push_macro("D3D_COMPILER_VERSION")
#undef D3D_COMPILER_VERSION
#define D3D_COMPILER_VERSION 47
#include "vkd3d_d3d11shader.h"
#include "vkd3d_d3d12shader.h"
#pragma pop_macro("D3D_COMPILER_VERSION")
#endif
#endif
