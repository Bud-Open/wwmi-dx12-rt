// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "../addon_common.h"
#include "../config.h"
#include "../mods/catalog_reload_gate.hpp"
#include "../mods/claim_state.h"
#include "../mods/skeleton.h"
#include "../draw/draw_inject.h"
#include "../hooks/resource_tracker.h"
#include "../textures/texture_module.h"
#include "../migoto/dx12_pipeline.h"
#include "../../src/mod_loader.h"
#include <wrl/client.h>

void RtBeginCatalogReload() noexcept;
void RtEndCatalogReload() noexcept;
void RtResetGateCounts() noexcept;

namespace wwmi::present_reload {

inline void RequestReload(wwmi::catalog_reload::Trigger trig) noexcept
{
    g_reload_trigger.store(static_cast<int>(trig), std::memory_order_release);
    g_reload_requested.store(true, std::memory_order_release);
}

inline bool TakeReloadRequest(wwmi::catalog_reload::Trigger* out_trigger) noexcept
{
    if (!g_reload_requested.exchange(false, std::memory_order_acq_rel)) return false;
    const int raw = g_reload_trigger.exchange(0, std::memory_order_acq_rel);
    if (out_trigger) {
        *out_trigger = (raw == static_cast<int>(wwmi::catalog_reload::Trigger::HotkeyF10))
            ? wwmi::catalog_reload::Trigger::HotkeyF10
            : wwmi::catalog_reload::Trigger::Overlay;
    }
    return true;
}

// CPU-side independent fence drain per queue (never calls cross-queue ID3D12CommandQueue::Wait,
// preserving Streamline DLSS-G PresentQueue/GameQueue deadlock safety).
inline void WaitQueueIdle(ID3D12CommandQueue* q) noexcept
{
    if (!q || !g_d3d12_device) return;
    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    if (FAILED(g_d3d12_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return;
    if (FAILED(q->Signal(fence.Get(), 1))) return;
    if (fence->GetCompletedValue() < 1) {
        if (HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
            if (SUCCEEDED(fence->SetEventOnCompletion(1, ev)))
                WaitForSingleObject(ev, 2000);
            CloseHandle(ev);
        }
    }
}

inline void FlushAndClearModCatalog(reshade::api::command_queue* queue, bool unstamp_game_heaps)
{
    auto* q12 = queue ? reinterpret_cast<ID3D12CommandQueue*>(queue->get_native()) : nullptr;
    auto* exec_q = reinterpret_cast<ID3D12CommandQueue*>(const_cast<void*>(g_claim_exec_queue.load(std::memory_order_relaxed)));
    auto* game_q = reinterpret_cast<ID3D12CommandQueue*>(g_game_submit_queue.load(std::memory_order_relaxed));

    WaitQueueIdle(q12);
    if (exec_q && exec_q != q12) WaitQueueIdle(exec_q);
    if (game_q && game_q != q12 && game_q != exec_q) WaitQueueIdle(game_q);

    MigotoPort::PollDetachedUploadCompletions();

    // Non-RT path: restore all in-place stamped mod SRVs in game heaps before ModLoader::Reload
    // destroys old mod texture resources, preventing dangling SRV pointers / GPU page faults.
    if (unstamp_game_heaps) {
        const UnstampTally ut = UnstampAll(TexHoldForRetry);
        logger::write("RELOAD: unstamped recorded=%u cpu_only=%u cpu_only_stamped=%zu",
            ut.recorded, ut.cpu_only, ut.cpu_only_stamped);
    }

    ModLoader::Reload();
    ModLoader::Tick();

    g_geomods.clear();
    g_ns_to_mod.clear();
    g_merged_comps.clear();
    g_first_to_comp.clear();
    g_first_to_shared.clear();
    g_ibhash_slot.clear();
    g_mod_index_end.clear();
    g_ps_slot_queries.store(false, std::memory_order_release);
    g_geom_loaded = false;
    g_merged_loaded = false;
    g_texovr_ready = false;

    {
        std::lock_guard l(g_res_to_mod_mtx);
        g_res_to_mod_srv.clear();
    }
    ClearClaimStateForReload();
    ResetDrawCompForReload();
    RtResetGateCounts();
}

} // namespace wwmi::present_reload
