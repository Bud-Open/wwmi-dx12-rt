// SPDX-License-Identifier: GPL-3.0-only
#include "dxc_custom_shader_policy.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

void WriteLe32(std::vector<uint8_t>& out, size_t off, uint32_t v)
{
    out[off + 0] = (uint8_t)(v & 0xFFu);
    out[off + 1] = (uint8_t)((v >> 8) & 0xFFu);
    out[off + 2] = (uint8_t)((v >> 16) & 0xFFu);
    out[off + 3] = (uint8_t)((v >> 24) & 0xFFu);
}

std::vector<uint8_t> MakeContainer(uint32_t part_fourcc, bool nonzero_hash)
{
    // 32-byte DXBC header + 4-byte part offset table + 8-byte part header + 4-byte payload = 48 bytes
    std::vector<uint8_t> buf(48, 0);
    WriteLe32(buf, 0, 0x43425844u); // 'DXBC'
    if (nonzero_hash) buf[4] = 0xAB;
    WriteLe32(buf, 20, 1u);         // version
    WriteLe32(buf, 24, 48u);        // total size
    WriteLe32(buf, 28, 1u);         // part count
    WriteLe32(buf, 32, 36u);        // part[0] offset
    WriteLe32(buf, 36, part_fourcc);
    WriteLe32(buf, 40, 4u);         // part[0] payload size
    return buf;
}

bool ContainsPair(const std::vector<std::string>& args, const std::string& a, const std::string& b)
{
    for (size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == a && args[i + 1] == b) return true;
    }
    return false;
}

bool ContainsFlag(const std::vector<std::string>& args, const std::string& flag)
{
    for (const auto& s : args) {
        if (s == flag) return true;
    }
    return false;
}

} // namespace

int main()
{
    using namespace MigotoPort;

    // 1. Backend selection policy: Wine + DXC -> DXC primary; native Windows -> D3DCompile primary.
    assert(SelectCustomShaderBackend(true, true) == CustomShaderBackend::DxcPrimary);
    assert(SelectCustomShaderBackend(true, false) == CustomShaderBackend::D3DCompilePrimary);
    assert(SelectCustomShaderBackend(false, true) == CustomShaderBackend::D3DCompilePrimary);
    assert(SelectCustomShaderBackend(false, false) == CustomShaderBackend::D3DCompilePrimary);

    // 2. Container detection & bounds safety.
    const auto dxil_signed = MakeContainer(0x4C495844u /*DXIL*/, true);
    const auto dxil_unsigned = MakeContainer(0x4C495844u /*DXIL*/, false);
    const auto dxbc_sheX = MakeContainer(0x58454853u /*SHEX*/, true);
    assert(IsDxilContainer(dxil_signed.data(), dxil_signed.size()));
    assert(IsDxilContainer(dxil_unsigned.data(), dxil_unsigned.size()));
    assert(!IsDxilContainer(dxbc_sheX.data(), dxbc_sheX.size()));
    assert(!HasDxbcContainerZeroHash(dxil_signed.data(), dxil_signed.size()));
    assert(HasDxbcContainerZeroHash(dxil_unsigned.data(), dxil_unsigned.size()));

    // Truncated / malformed containers must never crash or misclassify.
    assert(!IsDxilContainer(nullptr, 0));
    assert(!IsDxilContainer(dxil_signed.data(), 16));
    auto bad_off = dxil_signed;
    WriteLe32(bad_off, 32, 0xFFFF0000u);
    assert(!IsDxilContainer(bad_off.data(), bad_off.size()));
    auto bad_cnt = dxil_signed;
    WriteLe32(bad_cnt, 28, 999999u);
    assert(!IsDxilContainer(bad_cnt.data(), bad_cnt.size()));

    // 3. Cache tag separation prevents stale Wine SM5 caches shadowing DXC SM6 DXIL.
    assert(CustomShaderCacheTag('c', true) == "cs_6_0.dxc");
    assert(CustomShaderCacheTag('c', false) == "cs_5_0");
    assert(CustomShaderCacheTag('p', true) == "ps_6_0.dxc");
    assert(CustomShaderCacheTag('x', true).empty());

    // 4. Optimization level & flag translation (-HV 2018 mandatory for FXC-era vector || and ?:).
    {
        const auto args_o3 = BuildDxcCompileArgs(
            'c', 0x8000u /*OPTIMIZATION_LEVEL3*/,
            { { "COMPUTE_SHADER", "" }, { "FOO", "42" } },
            "Z:\\Mods\\Shaders", "Z:\\WWMI");
        assert(ContainsPair(args_o3, "-E", "main"));
        assert(ContainsPair(args_o3, "-T", "cs_6_0"));
        assert(ContainsPair(args_o3, "-HV", "2018"));
        assert(ContainsFlag(args_o3, "-O3"));
        assert(!ContainsFlag(args_o3, "-O0"));
        assert(!ContainsFlag(args_o3, "-O2"));
        assert(ContainsPair(args_o3, "-D", "COMPUTE_SHADER"));
        assert(ContainsPair(args_o3, "-D", "FOO=42"));
        assert(ContainsPair(args_o3, "-I", "Z:\\Mods\\Shaders"));
        assert(ContainsPair(args_o3, "-I", "Z:\\WWMI"));
    }
    {
        // OPTIMIZATION_LEVEL2 is (1<<14)|(1<<15) == 0xC000: must emit -O2 only, never -O0/-O3.
        const auto args_o2 = BuildDxcCompileArgs('v', 0xC000u, {}, "", "");
        assert(ContainsPair(args_o2, "-T", "vs_6_0"));
        assert(ContainsFlag(args_o2, "-O2"));
        assert(!ContainsFlag(args_o2, "-O0"));
        assert(!ContainsFlag(args_o2, "-O3"));
    }
    {
        // SKIP_OPTIMIZATION overrides O0..O3.
        const auto args_od = BuildDxcCompileArgs('p', 0x8004u | 0x0001u | 0x0008u, {}, "dir", "dir");
        assert(ContainsFlag(args_od, "-Od"));
        assert(ContainsFlag(args_od, "-Zi"));
        assert(ContainsFlag(args_od, "-Zpr"));
        assert(!ContainsFlag(args_od, "-O3"));
    }

    std::puts("test_custom_shader_dxc: OK");
    return 0;
}
