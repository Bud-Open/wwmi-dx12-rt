// uid_hide.h -- OURS. A5: the player's UID kept off the screen (docs/notes/core/uid_hide.md).
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <reshade.hpp>
#include "uid_hide_policy.hpp"
#include "../rabbitfx/rfx_dxil.h"

class UidHide {
public:
    // The game's UI text pixel shader, told by its interface.
    static bool IsTextShader(const void* code, size_t size);
    // Where the UID is drawn on a back buffer encoded by EncodeUidTarget(width, height, keep_menus).
    static std::vector<RfxDxilCut> Cuts(uint32_t target);

    void     NoteBackBuffer(reshade::api::swapchain* sc);
    uint32_t Target(bool hide_uid = true, bool keep_menus = false, bool hide_coords = false) const
    {
        const uint32_t base = target_.load(std::memory_order_acquire);
        if (!base) return 0u;
        return wwmi::uid_hide_policy::EncodeHudCutTarget(
            wwmi::uid_hide_policy::UidTargetWidth(base),
            wwmi::uid_hide_policy::UidTargetHeight(base),
            hide_uid,
            keep_menus,
            hide_coords);
    }

private:
    std::atomic<uint32_t> target_{ 0 }; // base resolution (keep_menus=false)
};

inline UidHide g_uid_hide;
