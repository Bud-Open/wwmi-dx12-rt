#include "uid_hide_policy.hpp"

#include <cstdio>
#include <cstdlib>

using namespace wwmi::uid_hide_policy;

namespace {

void Expect(bool cond, const char* expr, int line)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        std::exit(1);
    }
}

#define EXPECT(x) Expect((x), #x, __LINE__)

void TestTargetEncoding()
{
    // Standard 4K UHD & Ultrawide encoding across all HUD cut combinations
    const uint32_t t4k_all = EncodeUidTarget(3840, 2160, false);
    const uint32_t t4k_overlay = EncodeUidTarget(3840, 2160, true);
    const uint32_t t4k_coords_only = EncodeHudCutTarget(3840, 2160, false, false, true);
    const uint32_t t4k_all_coords = EncodeHudCutTarget(3840, 2160, true, false, true);
    const uint32_t t4k_overlay_coords = EncodeHudCutTarget(3840, 2160, true, true, true);
    const uint32_t t4k_none = EncodeHudCutTarget(3840, 2160, false, true, false);

    EXPECT(t4k_all != 0u);
    EXPECT(t4k_overlay != 0u);
    EXPECT(t4k_coords_only != 0u);
    EXPECT(t4k_all_coords != 0u);
    EXPECT(t4k_overlay_coords != 0u);
    EXPECT(t4k_none == 0u);

    // Every mode combination must produce a distinct target key for PSO variant caching
    EXPECT(t4k_all != t4k_overlay);
    EXPECT(t4k_all != t4k_coords_only);
    EXPECT(t4k_all != t4k_all_coords);
    EXPECT(t4k_overlay != t4k_overlay_coords);
    EXPECT(t4k_all_coords != t4k_overlay_coords);

    EXPECT(UidTargetWidth(t4k_all) == 3840u);
    EXPECT(UidTargetHeight(t4k_all) == 2160u);
    EXPECT(UidTargetHideUid(t4k_all));
    EXPECT(!UidTargetKeepMenus(t4k_all));
    EXPECT(!UidTargetHideCoords(t4k_all));

    EXPECT(UidTargetWidth(t4k_overlay) == 3840u);
    EXPECT(UidTargetHeight(t4k_overlay) == 2160u);
    EXPECT(UidTargetHideUid(t4k_overlay));
    EXPECT(UidTargetKeepMenus(t4k_overlay));
    EXPECT(!UidTargetHideCoords(t4k_overlay));

    EXPECT(UidTargetWidth(t4k_coords_only) == 3840u);
    EXPECT(UidTargetHeight(t4k_coords_only) == 2160u);
    EXPECT(!UidTargetHideUid(t4k_coords_only));
    EXPECT(!UidTargetKeepMenus(t4k_coords_only));
    EXPECT(UidTargetHideCoords(t4k_coords_only));

    EXPECT(UidTargetHideUid(t4k_overlay_coords));
    EXPECT(UidTargetKeepMenus(t4k_overlay_coords));
    EXPECT(UidTargetHideCoords(t4k_overlay_coords));

    // When hide_uid is false, keep_menus is normalized to false so coords-only maps to one key
    EXPECT(EncodeHudCutTarget(3840, 2160, false, true, true) == t4k_coords_only);

    const uint32_t t_uw = EncodeHudCutTarget(5120, 2160, true, true, true);
    EXPECT(UidTargetWidth(t_uw) == 5120u);
    EXPECT(UidTargetHeight(t_uw) == 2160u);
    EXPECT(UidTargetHideUid(t_uw));
    EXPECT(UidTargetKeepMenus(t_uw));
    EXPECT(UidTargetHideCoords(t_uw));

    // Invalid dimensions return 0
    EXPECT(EncodeUidTarget(0, 1080, false) == 0u);
    EXPECT(EncodeUidTarget(1920, 0, true) == 0u);
    EXPECT(EncodeUidTarget(20000, 1080, false) == 0u);
    EXPECT(EncodeUidTarget(1920, 20000, false) == 0u);
}

void TestRtAndNormalModeGate()
{
    // Non-RT normal mode: works when addon enabled, off when disabled or hide_uid off
    EXPECT(ShouldNoteUidBackBuffer(true, false, false, false));
    EXPECT(ShouldApplyUidHide(true, false, false, false));
    EXPECT(!ShouldNoteUidBackBuffer(false, false, false, false));
    EXPECT(!ShouldApplyUidHide(false, false, false, false));
    EXPECT(!ShouldNoteUidBackBuffer(true, true, false, false));
    EXPECT(!ShouldApplyUidHide(true, true, false, false));

    // Hardware RT mode: g_addon_disabled is true, but rt_pack_active is true -> MUST run!
    EXPECT(ShouldNoteUidBackBuffer(true, true, true, false));
    EXPECT(ShouldApplyUidHide(true, true, true, false));
    EXPECT(!ShouldNoteUidBackBuffer(false, true, true, false));
    EXPECT(!ShouldApplyUidHide(false, true, true, false));

    // Faulted state: always blocked
    EXPECT(!ShouldNoteUidBackBuffer(true, false, false, true));
    EXPECT(!ShouldApplyUidHide(true, false, false, true));
    EXPECT(!ShouldNoteUidBackBuffer(true, true, true, true));
    EXPECT(!ShouldApplyUidHide(true, true, true, true));
}

} // namespace

int main()
{
    TestTargetEncoding();
    TestRtAndNormalModeGate();
    std::printf("OK: test_uid_hide_rt\n");
    return 0;
}
