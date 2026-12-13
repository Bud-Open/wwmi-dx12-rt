// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "rt_draw_identity_receipt.h"
#include <array>
#include <cstdio>
#include <cstdint>
#include <string_view>

namespace wwmi::rt_diag {

// Optional WWMI_RtLogDiagnostic_v1 export. Borrowed UTF-8, no terminating
// NUL in the byte count. No CRT objects or ownership cross the DLL boundary.
using Sink = void (*)(const char*, std::uint32_t) noexcept;
inline constexpr std::size_t max_bytes = 4095; // logger::vwrite buffer minus NUL

template<class Host>
inline void emit(Host host, Sink sink, const char* message)
{
    host(message);
    if (!sink || !message) return;
    const auto size = std::char_traits<char>::length(message);
    if (size && size <= max_bytes) sink(message, static_cast<std::uint32_t>(size));
}

enum class Route { ignore, capability, discovery, mod, detail };

inline Route route(std::string_view line, bool debug) noexcept
{
    if (line.empty() || line.size() > max_bytes || line.find_first_of("\r\n\0", 0, 3) != line.npos)
        return Route::ignore;
    // Device creation precedes the first chance to turn on A2 in the overlay.
    if (line.starts_with("RT-NATIVE-DISCOVERY capability ")) return Route::capability;
    if (!debug) return Route::ignore;
    if (line.starts_with("RT-NATIVE-DISCOVERY summary ") ||
        line.starts_with("RT-NATIVE-DISCOVERY published ") ||
        line.starts_with("RT-NATIVE-DISCOVERY probe_reject ") ||
        line.starts_with("RT-NATIVE-DISCOVERY blas_near_miss ")) return Route::discovery;
    if (line.starts_with("RT Mod ")) return Route::mod;
    if (line.starts_with("RT-SKIN-CLASSIFY ") || line.starts_with("RT-ID-SYNTH-DIAG ")) return Route::detail;
    return Route::ignore;
}

inline const char* identify_reason(unsigned n) noexcept
{
    switch(n){
    case WWMI_RT_IDENTIFY_OK:return "identified";
    case WWMI_RT_IDENTIFY_QUERY:return "query_contract";
    case WWMI_RT_IDENTIFY_DEVICE:return "device";
    case WWMI_RT_IDENTIFY_INACTIVE:return "inactive";
    case WWMI_RT_IDENTIFY_RECORDING:return "recording_unknown";
    case WWMI_RT_IDENTIFY_RAW_SUBVIEW:return "no_live_blas_subview";
    case WWMI_RT_IDENTIFY_VERTEX_RANGE:return "vertex_range";
    case WWMI_RT_IDENTIFY_INDEX_RANGE:return "index_range";
    case WWMI_RT_IDENTIFY_RESOURCE_KEYS:return "resource_key_mismatch";
    case WWMI_RT_IDENTIFY_ORDER_PENDING:return "order_pending";
    case WWMI_RT_IDENTIFY_AMBIGUOUS:return "ambiguous";
    case WWMI_RT_IDENTIFY_SOURCE_EXPIRED:return "source_expired";
    default:return "unknown";
    }
}

// Format only when emitting the existing periodic/detach summary. Index zero
// on a failed call means no failure code was returned, not a successful match.
using MissCounts = std::array<unsigned long long, WWMI_RT_IDENTIFY_SOURCE_EXPIRED + 1>;
inline std::array<char, 640> describe_misses(const MissCounts& counts) noexcept
{
    std::array<char, 640> text{"none"};
    std::size_t used = 0;
    for (unsigned i = 0; i < counts.size(); ++i) {
        if (!counts[i]) continue;
        const auto n = std::snprintf(text.data() + used, text.size() - used, "%s%s:%llu",
            used ? "," : "", i ? identify_reason(i) : "unspecified", counts[i]);
        if (n < 0 || std::size_t(n) >= text.size() - used) break;
        used += std::size_t(n);
    }
    return text;
}

} // namespace wwmi::rt_diag
