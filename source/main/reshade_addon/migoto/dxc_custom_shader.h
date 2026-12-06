// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "dxc_custom_shader_policy.hpp"
#include <d3dcommon.h>
#include <d3d12shader.h>
#include <string>

namespace MigotoPort {

// Optional explicit directory containing dxcompiler.dll and dxil.dll (e.g. g_cso_dir + L"\\dxc").
void SetCustomShaderDxcDir(const wchar_t* dir);

bool IsRunningUnderWine();
bool IsCustomShaderDxcAvailable();
bool PreferDxcForCustomShaders();

bool CompileCustomShaderWithDxc(
    const void* src,
    size_t src_size,
    const wchar_t* wpath,
    char stage_type,
    const D3D_SHADER_MACRO* macros,
    UINT compile_flags,
    ID3DInclude* include_handler,
    ID3DBlob** ppBytecode,
    std::string* error_out);

bool ReflectDxilShader(const void* data, size_t size, ID3D12ShaderReflection** out_refl);

} // namespace MigotoPort
