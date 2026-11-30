#pragma once

#include <cstdint>

namespace wwmi::uid_hide_policy {

inline constexpr uint32_t kUidTargetDimMask = 0x3FFFu;      // 14 bits per axis (up to 16383x16383)
inline constexpr uint32_t kUidTargetHideUidBit = 0x10000000u;
inline constexpr uint32_t kUidTargetKeepMenusBit = 0x20000000u;
inline constexpr uint32_t kUidTargetHideCoordsBit = 0x40000000u;

constexpr uint32_t EncodeHudCutTarget(uint32_t width, uint32_t height,
    bool hide_uid, bool keep_menus, bool hide_coords) noexcept
{
    if (width == 0 || height == 0 || width > kUidTargetDimMask || height > kUidTargetDimMask)
        return 0u;
    if (!hide_uid && !hide_coords)
        return 0u;
    return ((width & kUidTargetDimMask) << 14) | (height & kUidTargetDimMask) |
        (hide_uid ? kUidTargetHideUidBit : 0u) |
        ((hide_uid && keep_menus) ? kUidTargetKeepMenusBit : 0u) |
        (hide_coords ? kUidTargetHideCoordsBit : 0u);
}

constexpr uint32_t EncodeUidTarget(uint32_t width, uint32_t height, bool keep_menus) noexcept
{
    return EncodeHudCutTarget(width, height, true, keep_menus, false);
}

constexpr uint32_t UidTargetWidth(uint32_t target) noexcept
{
    return (target >> 14) & kUidTargetDimMask;
}

constexpr uint32_t UidTargetHeight(uint32_t target) noexcept
{
    return target & kUidTargetDimMask;
}

constexpr bool UidTargetHideUid(uint32_t target) noexcept
{
    return (target & kUidTargetHideUidBit) != 0u;
}

constexpr bool UidTargetKeepMenus(uint32_t target) noexcept
{
    return (target & kUidTargetKeepMenusBit) != 0u;
}

constexpr bool UidTargetHideCoords(uint32_t target) noexcept
{
    return (target & kUidTargetHideCoordsBit) != 0u;
}

constexpr bool ShouldNoteUidBackBuffer(bool any_hud_cut, bool addon_disabled, bool rt_pack_active,
    bool faulted) noexcept
{
    return any_hud_cut && !faulted && (!addon_disabled || rt_pack_active);
}

constexpr bool ShouldApplyUidHide(bool any_hud_cut, bool addon_disabled, bool rt_pack_active,
    bool faulted) noexcept
{
    return any_hud_cut && !faulted && (!addon_disabled || rt_pack_active);
}

} // namespace wwmi::uid_hide_policy
