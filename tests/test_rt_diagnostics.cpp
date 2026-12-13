// SPDX-License-Identifier: GPL-3.0-only
#include "rt_diagnostics.hpp"
#include <cassert>
#include <cstdio>
#include <string>
#include <string_view>

using namespace wwmi::rt_diag;
using namespace std::literals;

static std::string received;
static unsigned calls;

static void record(const char* data, std::uint32_t bytes) noexcept
{
    ++calls;
    received.assign(data, bytes);
}

int main()
{
    const auto check = [](std::string_view line, Route enabled, Route disabled = Route::ignore) {
        assert(route(line, false) == disabled);
        assert(route(line, true) == enabled);
    };
    check("RT-NATIVE-DISCOVERY capability device=1 enabled=0 reason=host_v3_missing",
          Route::capability, Route::capability);
    check("RT-NATIVE-DISCOVERY published device=1 components=3", Route::discovery);
    check("RT-NATIVE-DISCOVERY probe_reject device=1 reason=input", Route::discovery);
    check("RT-NATIVE-DISCOVERY blas_near_miss valid_descs=1", Route::discovery);
    check("RT Mod 42: missing native profile", Route::mod);
    check("RT-SKIN-CLASSIFY unknown kind=0", Route::detail);
    check("RT-ID-SYNTH-DIAG comp=2 found=0/1", Route::detail);

    check("", Route::ignore);
    check("RT Mod 42: ok\rforged", Route::ignore);
    check("RT-NATIVE-DISCOVERY capability enabled=1\nforged", Route::ignore);
    check("RT Mod 42: ok\0hidden"sv, Route::ignore);
    check("other RT Mod 42: missing", Route::ignore);
    check("RT Model 42", Route::ignore);
    check("RT-OTHER device=1", Route::ignore);

    std::string summary = "RT-NATIVE-DISCOVERY summary device=1 progress=100% ";
    const auto tail = " reject_attempts=writer_missing:1"sv;
    summary.resize(4095 - tail.size(), 'x');
    summary += tail;
    check(summary, Route::discovery);
    check(summary + "!", Route::ignore);

    unsigned host_calls = 0;
    const auto host = [&](const char* message) {
        ++host_calls;
        assert(summary == message);
    };
    // Old hosts only have the ReShade channel.
    emit(host, nullptr, summary.c_str());
    assert(host_calls == 1 && calls == 0);
    emit(host, record, summary.c_str());
    assert(host_calls == 2 && calls == 1 && received == summary);
    // A disabled ReShade logger must not suppress the separate sink.
    emit([](const char*) {}, record, "RT Mod 42: %s");
    assert(calls == 2 && received == "RT Mod 42: %s");
    const auto oversized = summary + "!";
    emit([&](const char* text) { assert(oversized == text); ++host_calls; }, record, oversized.c_str());
    assert(host_calls == 3 && calls == 2);

    MissCounts counts{};
    assert(describe_misses(counts).data() == "none"sv);
    counts[5] = 7;
    assert(describe_misses(counts).data() == "no_live_blas_subview:7"sv);
    counts[0] = 1;
    counts[WWMI_RT_IDENTIFY_INDEX_RANGE] = 4;
    assert(describe_misses(counts).data() ==
           "unspecified:1,no_live_blas_subview:7,index_range:4"sv);
    counts.fill(18446744073709551615ULL);
    const std::string all = describe_misses(counts).data();
    assert(all.ends_with("source_expired:18446744073709551615"));
    assert(all.find(",unknown:") == std::string::npos);
    std::puts("OK: test_rt_diagnostics");
}
