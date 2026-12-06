// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace MigotoPort {

enum class CustomShaderBackend {
    D3DCompilePrimary,
    DxcPrimary,
};

inline CustomShaderBackend SelectCustomShaderBackend(bool is_wine, bool dxc_available)
{
    return (is_wine && dxc_available) ? CustomShaderBackend::DxcPrimary
                                      : CustomShaderBackend::D3DCompilePrimary;
}

inline uint32_t ReadLe32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// Returns true iff `data` is a well-formed DXBC container holding a DXIL ('DXIL'/'ILDB') part.
inline bool IsDxilContainer(const void* data, size_t size)
{
    if (!data || size < 32) return false;
    const auto* b = static_cast<const uint8_t*>(data);
    constexpr uint32_t kDxbcMagic = 0x43425844u; // 'DXBC'
    constexpr uint32_t kDxilPart  = 0x4C495844u; // 'DXIL'
    constexpr uint32_t kIldbPart  = 0x42444C49u; // 'ILDB'
    if (ReadLe32(b) != kDxbcMagic) return false;

    const uint32_t total_size = ReadLe32(b + 24);
    const uint32_t part_count = ReadLe32(b + 28);
    if (total_size < 32 || total_size > size) return false;
    if (part_count == 0 || part_count > 4096) return false;
    if (32u + (size_t)part_count * 4u > size) return false;

    for (uint32_t i = 0; i < part_count; ++i) {
        const uint32_t off = ReadLe32(b + 32u + (size_t)i * 4u);
        if ((size_t)off + 8u > size) return false;
        const uint32_t fourcc = ReadLe32(b + off);
        const uint32_t ps     = ReadLe32(b + off + 4u);
        if ((size_t)off + 8u + (size_t)ps > size) return false;
        if (fourcc == kDxilPart || fourcc == kIldbPart) return true;
    }
    return false;
}

inline bool HasDxbcContainerZeroHash(const void* data, size_t size)
{
    if (!data || size < 20) return false;
    const auto* b = static_cast<const uint8_t*>(data);
    if (ReadLe32(b) != 0x43425844u) return false;
    for (size_t i = 4; i < 20; ++i) {
        if (b[i] != 0) return false;
    }
    return true;
}

inline std::string DxcTargetProfile(char stage_type)
{
    switch (stage_type) {
    case 'v': return "vs_6_0";
    case 'h': return "hs_6_0";
    case 'd': return "ds_6_0";
    case 'g': return "gs_6_0";
    case 'p': return "ps_6_0";
    case 'c': return "cs_6_0";
    default:  return {};
    }
}

// Separate FXC SM5 and DXC SM6 cache filenames so stale Wine DXBC caches never shadow DXIL.
inline std::string CustomShaderCacheTag(char stage_type, bool use_dxc)
{
    const std::string prof = DxcTargetProfile(stage_type);
    if (prof.empty()) return {};
    if (use_dxc) return prof + ".dxc";
    std::string sm5;
    sm5.push_back(stage_type);
    sm5 += "s_5_0";
    return sm5;
}

// Maps D3DCOMPILE_* flags, macros, and include dirs into DXC -HV 2018 CLI arguments.
inline std::vector<std::string> BuildDxcCompileArgs(
    char stage_type,
    uint32_t compile_flags,
    const std::vector<std::pair<std::string, std::string>>& macros,
    const std::string& include_dir,
    const std::string& migoto_dir)
{
    std::vector<std::string> args;
    const std::string prof = DxcTargetProfile(stage_type);
    if (prof.empty()) return args;

    args.push_back("-E");
    args.push_back("main");
    args.push_back("-T");
    args.push_back(prof);
    args.push_back("-HV");
    args.push_back("2018");

    constexpr uint32_t kFlagDebug           = 1u << 0;
    constexpr uint32_t kFlagSkipOpt         = 1u << 2;
    constexpr uint32_t kFlagRowMajor        = 1u << 3;
    constexpr uint32_t kFlagColMajor        = 1u << 4;
    constexpr uint32_t kFlagBackwardsCompat = 1u << 12;
    constexpr uint32_t kFlagIeeeStrict      = 1u << 13;
    constexpr uint32_t kFlagOpt0            = 1u << 14;
    constexpr uint32_t kFlagOpt3            = 1u << 15;
    constexpr uint32_t kFlagOptMask         = kFlagOpt0 | kFlagOpt3; // Opt2 = Opt0 | Opt3
    constexpr uint32_t kFlagWarnAsError     = 1u << 18;
    constexpr uint32_t kFlagAllResBound     = 1u << 21;

    if (compile_flags & kFlagSkipOpt) {
        args.push_back("-Od");
    } else {
        const uint32_t opt = compile_flags & kFlagOptMask;
        if (opt == kFlagOptMask)      args.push_back("-O2");
        else if (opt == kFlagOpt3)    args.push_back("-O3");
        else if (opt == kFlagOpt0)    args.push_back("-O0");
        else                          args.push_back("-O1");
    }

    if (compile_flags & kFlagDebug)           args.push_back("-Zi");
    if (compile_flags & kFlagRowMajor)        args.push_back("-Zpr");
    if (compile_flags & kFlagColMajor)        args.push_back("-Zpc");
    if (compile_flags & kFlagBackwardsCompat) args.push_back("-Gec");
    if (compile_flags & kFlagIeeeStrict)      args.push_back("-Gis");
    if (compile_flags & kFlagWarnAsError)     args.push_back("-WX");
    if (compile_flags & kFlagAllResBound)     args.push_back("-all_resources_bound");

    for (const auto& m : macros) {
        if (m.first.empty()) continue;
        args.push_back("-D");
        if (m.second.empty()) args.push_back(m.first);
        else                  args.push_back(m.first + "=" + m.second);
    }

    if (!include_dir.empty()) {
        args.push_back("-I");
        args.push_back(include_dir);
    }
    if (!migoto_dir.empty() && migoto_dir != include_dir) {
        args.push_back("-I");
        args.push_back(migoto_dir);
    }
    return args;
}

} // namespace MigotoPort
