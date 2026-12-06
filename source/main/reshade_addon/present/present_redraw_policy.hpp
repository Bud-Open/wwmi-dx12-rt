#pragma once

#include <cstdint>

namespace wwmi::present_redraw_policy {

// Tracks GPU commands recorded specifically onto the active EngineRedrawTick
// command list so truly empty redraw frames can skip PresentQueue submission
// and fence signalling (preventing unnecessary Streamline PresentQueue
// contention and ring-fence stalls when toggling DLSS-G on menu transitions).
struct RedrawActivity {
    uint32_t draws = 0;
    uint32_t dispatches = 0;
    uint32_t clears = 0;
    uint32_t uploads = 0;
    uint32_t barriers = 0;

    [[nodiscard]] constexpr bool HasGpuWork() const noexcept
    {
        return (draws | dispatches | clears | uploads | barriers) != 0;
    }
};

[[nodiscard]] constexpr bool ShouldFlushImmediateBeforeRedraw(const RedrawActivity& after_redraw,
    bool flush_immediate_enabled) noexcept
{
    return flush_immediate_enabled && after_redraw.draws > 0;
}

[[nodiscard]] constexpr bool ShouldSubmitRedrawList(const RedrawActivity& final_activity) noexcept
{
    return final_activity.HasGpuWork();
}

} // namespace wwmi::present_redraw_policy
