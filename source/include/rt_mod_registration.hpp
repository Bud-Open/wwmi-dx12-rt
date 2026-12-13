#pragma once
#include "rt_mod_source.h"

namespace wwmi::rt_mod {
// WWMI's [Present] registers the Mod on first detection. A rejected
// registration (-1), a manual toggle and a disabled add-on must stay off.
constexpr uint32_t catalog_flags(bool user_disabled, bool enabled, bool skip_only,
                                 float mod_id, float object_detected) noexcept
{
    const uint32_t kind = skip_only ? WWMI_RT_MOD_SKIP_ONLY : 0u;
    if (user_disabled) return kind;
    if (enabled) return kind | WWMI_RT_MOD_ENABLED;
    if (!skip_only && mod_id == -1000.f && (object_detected == 0.f || object_detected == 1.f))
        return WWMI_RT_MOD_PENDING_REGISTRATION;
    return kind;
}
} // namespace wwmi::rt_mod
