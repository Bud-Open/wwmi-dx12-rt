// SPDX-License-Identifier: GPL-3.0-only
#include "tex_struct_fallback_policy.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

int main()
{
    using namespace wwmi_struct_tex;

    // 1. Non-RT Layer 3 gate checks.
    NonRtStructFallbackGateInput ok{};
    ok.disable_tex = false;
    ok.struct_fallback_enabled = true;
    ok.is_full_shadow_pass = false;
    ok.rtv_count = 4;
    ok.has_component = true;
    ok.queries_ps_slots = false;
    ok.has_rfx_tex = false;
    assert(ShouldRunNonRtStructFallback(ok));

    { auto g = ok; g.disable_tex = true; assert(!ShouldRunNonRtStructFallback(g)); }
    { auto g = ok; g.struct_fallback_enabled = false; assert(!ShouldRunNonRtStructFallback(g)); }
    { auto g = ok; g.is_full_shadow_pass = true; assert(!ShouldRunNonRtStructFallback(g)); }
    { auto g = ok; g.rtv_count = 1; assert(!ShouldRunNonRtStructFallback(g)); }
    { auto g = ok; g.rtv_count = 2; assert(ShouldRunNonRtStructFallback(g)); }
    { auto g = ok; g.has_component = false; assert(!ShouldRunNonRtStructFallback(g)); }
    { auto g = ok; g.queries_ps_slots = true; assert(!ShouldRunNonRtStructFallback(g)); }
    { auto g = ok; g.has_rfx_tex = true; assert(!ShouldRunNonRtStructFallback(g)); }

    // 2. Explicit ps-tN slots and duplicates are strictly preserved (never overwritten by fallback).
    const std::vector<SlotIdentity> explicit_ps = { { 0, 1 }, { 0, 3 } };
    const std::vector<SlotIdentity> candidates = { { 0, 1 }, { 0, 2 }, { 0, 2 }, { 1, 0 }, { 0, 3 } };
    const auto keep = FilterStructFallbackAdditions(explicit_ps, candidates);
    assert(keep.size() == 2);
    assert(keep[0] == 1); // (0, 2)
    assert(keep[1] == 3); // (1, 0)

    // Explicit signature differentiates different ps-tN sets for per-section cache invalidation.
    const uint64_t sig_a = HashSlotIdentities(explicit_ps);
    const uint64_t sig_b = HashSlotIdentities({ { 0, 1 } });
    assert(sig_a != sig_b);

    // 3. Shadow Table bind policy & no in-place fallback for struct-fallback slots.
    assert(ShouldBindNonRtShadowTable(false, true, false));
    assert(ShouldBindNonRtShadowTable(true, false, false));
    assert(!ShouldBindNonRtShadowTable(false, true, true));
    assert(!ShouldBindNonRtShadowTable(false, false, false));

    assert(ShouldStampSectPsInPlaceOnShadowFail(true));
    assert(!ShouldStampSectPsInPlaceOnShadowFail(false));

    std::puts("test_nonrt_struct_fallback_routing: OK");
    return 0;
}
