#pragma once

namespace wwmi::addon_disable_policy {

// Policy governing non-RT A1/F6 addon disable & re-enable behavior so disabling mods
// restores vanilla visuals cleanly without destroying live native descriptor tracking
// or stranding resident textures when the user re-enables mods with F6 / A1.
//
// Invariants:
// - Faulted sessions (`faulted == true`) never retain retry state or track disabled resources.
// - Hardware RT sessions (`rt_blocked == true`) toggle via `g_rt_user_disabled`, not
//   `SetAddonDisabled(false)`, and keep only passive texture-dimension/upload metadata.
// - When the paired native descriptor publisher is live, `OnNativeDescriptorWrite/Copy`
//   continuously updates `previous_heaps` even while `g_addon_disabled == true`, so
//   `SetAddonDisabled(false)` must NOT call `PreviousReset()` (which would permanently wipe
//   static CPU-only SRV heaps created at game startup).

inline constexpr bool ShouldHoldTexturesOnDisable(bool rt_blocked, bool faulted) noexcept
{
    return !rt_blocked && !faulted;
}

inline constexpr bool ShouldResetDescriptorsOnEnable(bool native_publisher_live) noexcept
{
    return !native_publisher_live;
}

inline constexpr bool ShouldRetryHeldTexturesOnEnable(bool rt_blocked, bool faulted) noexcept
{
    return !rt_blocked && !faulted;
}

inline constexpr bool ShouldTrackDisabledBufferInit(bool rt_blocked, bool faulted) noexcept
{
    return !rt_blocked && !faulted;
}

inline constexpr bool ShouldTrackDisabledTextureInit(bool faulted) noexcept
{
    return !faulted;
}

inline constexpr bool ShouldNoteDisabledTextureSlot(bool rt_blocked, bool faulted) noexcept
{
    return !rt_blocked && !faulted;
}

} // namespace wwmi::addon_disable_policy
