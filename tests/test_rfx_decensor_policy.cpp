// SPDX-License-Identifier: GPL-3.0-only
#include "rfx_decensor_policy.hpp"

#include <cassert>
#include <iostream>
#include <string>

namespace {

using wwmi::rfx_decensor::NeutralizeBayerDitherOpacityMasks;

void TestDualBayerNeutralizesCameraVolumeAndCameraScalar()
{
    std::string ir =
        "\n"
        "; --- Site 1 (select mask) ---\n"
        "  %2255 = fmul fast float %2254, 5.450000e+01\n"
        "  %2256 = fadd fast float %2255, 5.000000e-01\n"
        "  %2271 = fadd fast float %2270, 1.000000e+00\n"
        "  br label %2292\n"
        "\n"
        "; <label>:2272\n"
        "  %2273 = call %dx.types.CBufRet.f32 @dx.op.cbufferLoadLegacy.f32(i32 59, %dx.types.Handle %19, i32 164)\n"
        "  %2274 = extractvalue %dx.types.CBufRet.f32 %2273, 2\n"
        "  %2275 = extractvalue %dx.types.CBufRet.f32 %2273, 3\n"
        "  %2276 = call float @dx.op.binary.f32(i32 36, float %2274, float %2275)  ; FMin(a,b)\n"
        "  %2291 = call float @dx.op.binary.f32(i32 36, float %2276, float 1.000000e+00)  ; FMin(a,b)\n"
        "  br label %2292\n"
        "\n"
        "; <label>:2292                                    ; preds = %2272, %2204\n"
        "  %2293 = phi float [ %2260, %2204 ], [ %2291, %2272 ]\n"
        "  %2294 = phi float [ %2271, %2204 ], [ 0.000000e+00, %2272 ]\n"
        "  %2307 = call i32 @dx.op.binary.i32(i32 38, i32 %2306, i32 8)  ; IMin(a,b)\n"
        "  %2308 = getelementptr inbounds [9 x float], [9 x float]* @DITHER_THRESHOLDS_GLOBAL, i32 0, i32 %2307\n"
        "  %2309 = load float, float* %2308, align 4, !tbaa !71, !noalias !75\n"
        "  %2310 = fsub fast float %2299, %2309\n"
        "  %2311 = call float @dx.op.binary.f32(i32 35, float %2310, float 0.000000e+00)  ; FMax(a,b)\n"
        "  %2312 = call float @dx.op.binary.f32(i32 36, float %2311, float 1.000000e+00)  ; FMin(a,b)\n"
        "  %2313 = fadd fast float %2312, 0x3FD50F9F00000000\n"
        "  br label %2314\n"
        "\n"
        "; <label>:2314                                    ; preds = %2298, %2292\n"
        "  %2315 = phi float [ %2313, %2298 ], [ 1.000000e+00, %2292 ]\n"
        "  %2316 = fsub fast float 1.000000e+00, %2315\n"
        "  %2317 = fmul fast float %2316, %2294\n"
        "  %2318 = fadd fast float %2317, %2315\n"
        "  %2320 = call float @dx.op.binary.f32(i32 36, float %2194, float %2318)  ; FMin(a,b)\n"
        "  %2321 = fadd fast float %2320, 0xBFD54FDF40000000\n"
        "\n"
        "; --- Site 2 (discard, cross-reg B2 scalars + reversed phi order + CRLF) ---\r\n"
        "  %2510 = fmul fast float %2509, 5.450000e+01\r\n"
        "  %2511 = fadd fast float %2510, 5.000000e-01\r\n"
        "  %2526 = fadd fast float %2525, 1.000000e+00\r\n"
        "  br label %2548\r\n"
        "\r\n"
        "; <label>:2527\r\n"
        "  %2528 = call %dx.types.CBufRet.f32 @dx.op.cbufferLoadLegacy.f32(i32 59, %dx.types.Handle %19, i32 164)\r\n"
        "  %2529 = extractvalue %dx.types.CBufRet.f32 %2528, 3\r\n"
        "  %2530 = call %dx.types.CBufRet.f32 @dx.op.cbufferLoadLegacy.f32(i32 59, %dx.types.Handle %19, i32 165)\r\n"
        "  %2531 = extractvalue %dx.types.CBufRet.f32 %2530, 0\r\n"
        "  %2532 = call float @dx.op.binary.f32(i32 36, float %2529, float %2531)  ; FMin(a,b)\r\n"
        "  %2547 = call float @dx.op.binary.f32(i32 36, float %2532, float 1.000000e+00)  ; FMin(a,b)\r\n"
        "  br label %2548\r\n"
        "\r\n"
        "; <label>:2548                                    ; preds = %2527, %2459\r\n"
        "  %2549 = phi float [ %2515, %2459 ], [ %2547, %2527 ]\r\n"
        "  %2550 = phi float [ 0.000000e+00, %2527 ], [ %2526, %2459 ]\r\n"
        "  %2563 = call i32 @dx.op.binary.i32(i32 38, i32 %2562, i32 8)  ; IMin(a,b)\r\n"
        "  %2564 = getelementptr inbounds [9 x float], [9 x float]* @DITHER_THRESHOLDS_GLOBAL, i32 0, i32 %2563\r\n"
        "  %2565 = load float, float* %2564, align 4, !tbaa !68, !noalias !79\r\n"
        "  %2566 = fsub fast float %2555, %2565\r\n"
        "  %2567 = call float @dx.op.binary.f32(i32 35, float 0.000000e+00, float %2566)  ; FMax(a,b)\r\n"
        "  %2568 = call float @dx.op.binary.f32(i32 36, float 1.000000e+00, float %2567)  ; FMin(a,b)\r\n"
        "  %2569 = fadd fast float %2568, 0x3FD50F9F00000000\r\n"
        "  br label %2570\r\n"
        "\r\n"
        "; <label>:2570                                    ; preds = %2554, %2548\r\n"
        "  %2571 = phi float [ 1.000000e+00, %2548 ], [ %2569, %2554 ]\r\n"
        "  %2572 = fsub fast float 1.000000e+00, %2571\r\n"
        "  %2573 = fmul fast float %2550, %2572\r\n"
        "  %2574 = fadd fast float %2573, %2571\r\n"
        "  %2575 = call float @dx.op.binary.f32(i32 36, float %1925, float %2574)  ; FMin(dissolve, bayer)\r\n"
        "  %2576 = call float @dx.op.binary.f32(i32 36, float %2450, float %2575)  ; FMin(wipe, ...)\r\n"
        "  %2577 = fadd fast float %2576, 0xBFD54FDF40000000\r\n"
        "  %2578 = fcmp fast olt float %2577, 0.000000e+00\r\n"
        "  call void @dx.op.discard(i32 82, i1 %2578)  ; Discard(condition)\r\n";

    std::string ir_b = ir;

    const auto r1 = NeutralizeBayerDitherOpacityMasks(ir, 0);
    assert(r1.camera_volume_neutralized == 2);
    assert(r1.camera_scalar_neutralized == 2);
    assert(ir.find("%2276 = call float @dx.op.binary.f32(i32 36, float 1.000000e+00, float %2275)") != std::string::npos);
    assert(ir.find("%2532 = call float @dx.op.binary.f32(i32 36, float 1.000000e+00, float %2531)") != std::string::npos);
    assert(ir.find("%2294 = phi float [ 1.000000e+00, %2204 ], [ 0.000000e+00, %2272 ]") != std::string::npos);
    assert(ir.find("%2550 = phi float [ 0.000000e+00, %2527 ], [ 1.000000e+00, %2459 ]") != std::string::npos);
    assert(ir.find("%2577 = fadd fast float %2576, 0xBFD54FDF40000000") != std::string::npos);

    // Strictly idempotent on repeated execution.
    const std::string after_first = ir;
    const auto r2 = NeutralizeBayerDitherOpacityMasks(ir, 0);
    assert(r2.total() == 0);
    assert(ir == after_first);

    // Operand-1 mode neutralizes sB while keeping sA intact.
    const auto rb = NeutralizeBayerDitherOpacityMasks(ir_b, 1);
    assert(rb.camera_volume_neutralized == 2);
    assert(rb.camera_scalar_neutralized == 2);
    assert(ir_b.find("%2276 = call float @dx.op.binary.f32(i32 36, float %2274, float 1.000000e+00)") != std::string::npos);
    assert(ir_b.find("%2532 = call float @dx.op.binary.f32(i32 36, float %2529, float 1.000000e+00)") != std::string::npos);
}

void TestScreenWipeOnlyShaderUntouched()
{
    std::string ir =
        "\n"
        "; <label>:1788\n"
        "  %1789 = phi float [ %1787, %1734 ], [ 1.000000e+00, %704 ]\n"
        "  %1790 = call float @dx.op.binary.f32(i32 36, float %1789, float 1.000000e+00)  ; FMin(a,b)\n"
        "  %1791 = fadd fast float %1790, 0xBFD54FDF40000000\n"
        "  %1792 = fmul fast float %1791, 0x3FF7FCEE00000000\n"
        "  %1793 = fcmp fast olt float %1792, 0x3F50624DE0000000\n"
        "  %1794 = select i1 %1793, float 0.000000e+00, float 1.000000e+00\n";

    const std::string before = ir;
    const auto r = NeutralizeBayerDitherOpacityMasks(ir);
    assert(r.total() == 0);
    assert(ir == before);
}

void TestNativeCameraFadeCandidates()
{
    using wwmi::rfx_decensor::NativeCameraFadeCandidate;
    // Deferred colors can carry a compute-skinned stock mesh without a VS palette.
    static_assert(NativeCameraFadeCandidate(true, 7, true, false));
    static_assert(NativeCameraFadeCandidate(true, 1, true, true));
    static_assert(!NativeCameraFadeCandidate(true, 1, true, false));
    static_assert(!NativeCameraFadeCandidate(true, 0, true, true)); // depth/shadows
    static_assert(!NativeCameraFadeCandidate(true, 7, false, true)); // postFX
    static_assert(!NativeCameraFadeCandidate(false, 7, true, true)); // no drawable VS/PS
}

} // namespace

int main()
{
    TestDualBayerNeutralizesCameraVolumeAndCameraScalar();
    TestScreenWipeOnlyShaderUntouched();
    TestNativeCameraFadeCandidates();
    std::cout << "OK\n";
    return 0;
}
