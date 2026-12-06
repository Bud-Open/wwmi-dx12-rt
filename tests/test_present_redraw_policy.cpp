#include "present_redraw_policy.hpp"

#include <cassert>
#include <iostream>

int main()
{
    using namespace wwmi::present_redraw_policy;

    // 1. Completely empty redraw pass must skip submission and immediate flush.
    {
        RedrawActivity a{};
        assert(!a.HasGpuWork());
        assert(!ShouldSubmitRedrawList(a));
        assert(!ShouldFlushImmediateBeforeRedraw(a, true));
        assert(!ShouldFlushImmediateBeforeRedraw(a, false));
    }

    // 2. Own-list draw triggers both immediate flush (when enabled) and submit.
    {
        RedrawActivity a{};
        a.draws = 1;
        assert(a.HasGpuWork());
        assert(ShouldSubmitRedrawList(a));
        assert(ShouldFlushImmediateBeforeRedraw(a, true));
        assert(!ShouldFlushImmediateBeforeRedraw(a, false));
    }

    // 3. Any non-draw GPU activity (dispatch/clear/upload/barrier) must submit,
    //    without forcing ReShade immediate command-list flush unless a draw happened.
    {
        RedrawActivity disp{};
        disp.dispatches = 1;
        assert(ShouldSubmitRedrawList(disp));
        assert(!ShouldFlushImmediateBeforeRedraw(disp, true));

        RedrawActivity clr{};
        clr.clears = 1;
        assert(ShouldSubmitRedrawList(clr));
        assert(!ShouldFlushImmediateBeforeRedraw(clr, true));

        RedrawActivity upl{};
        upl.uploads = 1;
        assert(ShouldSubmitRedrawList(upl));
        assert(!ShouldFlushImmediateBeforeRedraw(upl, true));

        RedrawActivity bar{};
        bar.barriers = 1;
        assert(ShouldSubmitRedrawList(bar));
        assert(!ShouldFlushImmediateBeforeRedraw(bar, true));
    }

    std::cout << "OK\n";
    return 0;
}
