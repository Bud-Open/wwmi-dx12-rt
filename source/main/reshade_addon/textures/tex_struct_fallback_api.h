// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "tex_struct_fallback_policy.hpp"
#include "../rabbitfx/rabbitfx_bind.h"
#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <vector>

struct NonRtStructFallbackSlot {
    uint8_t                                param = 0;
    uint32_t                               offset = 0;
    D3D12_CPU_DESCRIPTOR_HANDLE            srv{ 0 };
    Microsoft::WRL::ComPtr<ID3D12Resource> res;
};

struct NonRtStructFallbackCache {
    bool                                 valid = false;
    uint64_t                             pso = 0;
    uint64_t                             explicit_sig = 0;
    std::vector<NonRtStructFallbackSlot> slots;
};

extern bool g_tex_struct_fallback;

void ApplyNonRtStructTexFallback(
    reshade::api::command_list* cmd_list,
    int dm,
    uint32_t comp_idx,
    uint32_t rtv_count,
    const std::vector<ShadowSlotOvr>& explicit_ps,
    std::vector<NonRtStructFallbackSlot>& out_slots);

void RtStopStructTexFallbackWorker();
