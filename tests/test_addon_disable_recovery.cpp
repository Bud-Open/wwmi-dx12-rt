#include "addon_disable_policy.hpp"

#include <cassert>
#include <initializer_list>

using namespace wwmi::addon_disable_policy;

int main()
{
    // Non-RT user F6/A1 disable & re-enable:
    // - Hold unstamped texture placements for retry
    // - Preserve live descriptor authority when native publisher is active
    // - Retry held textures on re-enable
    // - Keep lightweight buffer/texture metadata & SRV slot records fresh while disabled
    assert(ShouldHoldTexturesOnDisable(/*rt_blocked=*/false, /*faulted=*/false));
    assert(!ShouldResetDescriptorsOnEnable(/*native_publisher_live=*/true));
    assert(ShouldResetDescriptorsOnEnable(/*native_publisher_live=*/false));
    assert(ShouldRetryHeldTexturesOnEnable(/*rt_blocked=*/false, /*faulted=*/false));
    assert(ShouldTrackDisabledBufferInit(/*rt_blocked=*/false, /*faulted=*/false));
    assert(ShouldTrackDisabledTextureInit(/*faulted=*/false));
    assert(ShouldNoteDisabledTextureSlot(/*rt_blocked=*/false, /*faulted=*/false));

    // Hardware RT mode (rt_blocked=true, faulted=false):
    // - Toggles via g_rt_user_disabled, not SetAddonDisabled(false)
    // - Keeps passive texture metadata only; zero non-RT buffer/retry overhead
    assert(!ShouldHoldTexturesOnDisable(/*rt_blocked=*/true, /*faulted=*/false));
    assert(!ShouldRetryHeldTexturesOnEnable(/*rt_blocked=*/true, /*faulted=*/false));
    assert(!ShouldTrackDisabledBufferInit(/*rt_blocked=*/true, /*faulted=*/false));
    assert(ShouldTrackDisabledTextureInit(/*faulted=*/false));
    assert(!ShouldNoteDisabledTextureSlot(/*rt_blocked=*/true, /*faulted=*/false));

    // Faulted session (faulted=true): never retains retry state or tracks disabled resources.
    for (bool rt : { false, true }) {
        assert(!ShouldHoldTexturesOnDisable(rt, true));
        assert(!ShouldRetryHeldTexturesOnEnable(rt, true));
        assert(!ShouldTrackDisabledBufferInit(rt, true));
        assert(!ShouldTrackDisabledTextureInit(true));
        assert(!ShouldNoteDisabledTextureSlot(rt, true));
    }

    return 0;
}
