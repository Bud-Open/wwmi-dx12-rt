// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace wwmi_struct_tex {

struct NonRtStructFallbackGateInput {
    bool     disable_tex = false;
    bool     struct_fallback_enabled = false;
    bool     is_full_shadow_pass = false;
    uint32_t rtv_count = 0;
    bool     has_component = false;
    bool     queries_ps_slots = false;
    bool     has_rfx_tex = false;
};

inline bool ShouldRunNonRtStructFallback(const NonRtStructFallbackGateInput& in) noexcept
{
    return !in.disable_tex &&
        in.struct_fallback_enabled &&
        !in.is_full_shadow_pass &&
        in.rtv_count >= 2 &&
        in.has_component &&
        !in.queries_ps_slots &&
        !in.has_rfx_tex;
}

struct SlotIdentity {
    uint8_t  param = 0;
    uint32_t offset = 0;
};

inline uint64_t HashSlotIdentities(const std::vector<SlotIdentity>& slots) noexcept
{
    uint64_t h = 14695981039346656037ull;
    for (const auto& s : slots) {
        const uint64_t v = ((uint64_t)s.param << 32) | (uint64_t)s.offset;
        h ^= v;
        h *= 1099511628211ull;
    }
    return h;
}

// Filters fallback candidate indices, skipping any slot already claimed by an explicit ps-tN override
// or duplicated inside the candidate list.
inline std::vector<size_t> FilterStructFallbackAdditions(
    const std::vector<SlotIdentity>& explicit_ps,
    const std::vector<SlotIdentity>& candidates)
{
    std::vector<size_t>       keep;
    std::vector<SlotIdentity> seen = explicit_ps;
    keep.reserve(candidates.size());
    for (size_t i = 0; i < candidates.size(); ++i) {
        const auto& c = candidates[i];
        const bool  dup = std::any_of(seen.begin(), seen.end(), [&](const SlotIdentity& s) {
            return s.param == c.param && s.offset == c.offset;
        });
        if (dup) continue;
        seen.push_back(c);
        keep.push_back(i);
    }
    return keep;
}

inline bool ShouldBindNonRtShadowTable(bool sect_ps_shared, bool has_struct_fb, bool already_applied) noexcept
{
    return (sect_ps_shared || has_struct_fb) && !already_applied;
}

// Only explicit section ps-tN stamps may fall back to in-place stamping when Shadow Table bind fails;
// Layer 3 structural fallback NEVER mutates the game's live descriptor heap.
inline bool ShouldStampSectPsInPlaceOnShadowFail(bool sect_ps_shared) noexcept
{
    return sect_ps_shared;
}

} // namespace wwmi_struct_tex
