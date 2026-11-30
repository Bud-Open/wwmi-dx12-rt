#include "tex_upload_policy.hpp"

#include <cstdio>
#include <cstdlib>

using namespace wwmi::tex_upload_policy;

namespace {

void Expect(bool cond, const char* expr, int line)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        std::exit(1);
    }
}

#define EXPECT(x) Expect((x), #x, __LINE__)

void TestLaneClassification()
{
    // Background TexDeferWorker fresh texture create -> DetachedWorldTexture
    EXPECT(ClassifyUploadLane(true, true, true, false) == UploadLane::DetachedWorldTexture);
    EXPECT(ClassifyUploadLane(true, true, true, true) == UploadLane::DetachedWorldTexture);

    // Off-list fresh texture create (e.g. TexReplaceWorker or A12=OFF off-list) -> DetachedWorldTexture
    EXPECT(ClassifyUploadLane(true, true, false, false) == UploadLane::DetachedWorldTexture);

    // On-list synchronous create (LoadDeferredNow / A12=OFF during draw/compute) -> InlineSync
    EXPECT(ClassifyUploadLane(true, true, false, true) == UploadLane::InlineSync);

    // Dynamic texture update (Unmap / UpdateSubresource) -> InlineSync
    EXPECT(ClassifyUploadLane(true, false, false, true) == UploadLane::InlineSync);
    EXPECT(ClassifyUploadLane(true, false, true, false) == UploadLane::InlineSync);

    // Buffer upload -> InlineSync
    EXPECT(ClassifyUploadLane(false, true, true, false) == UploadLane::InlineSync);
    EXPECT(ClassifyUploadLane(false, false, false, false) == UploadLane::InlineSync);
}

void TestRingAndListDrainIsolation()
{
    // Detached world textures NEVER share the 8 MB upload ring
    EXPECT(!ShouldUseUploadRing(UploadLane::DetachedWorldTexture));
    EXPECT(ShouldUseUploadRing(UploadLane::InlineSync));

    // PresentQueue redraws and host CLs (allow_detached=false) NEVER steal detached world textures
    EXPECT(!ShouldDrainUploadOnList(UploadLane::DetachedWorldTexture, false));
    EXPECT(ShouldDrainUploadOnList(UploadLane::InlineSync, false));

    // GameQueue frame pass (allow_detached=true) drains both lanes
    EXPECT(ShouldDrainUploadOnList(UploadLane::DetachedWorldTexture, true));
    EXPECT(ShouldDrainUploadOnList(UploadLane::InlineSync, true));
}

void TestEngineFrameQueueGate()
{
    constexpr uint64_t kGameQueue = 0x6F462810ull;
    constexpr uint64_t kPresentQueue = 0x72477630ull;

    // DLSS-G ON FrameEndStep on RHIThread (bind_back_buffer=false): GameQueue -> drain detached
    EXPECT(ShouldDrainDetachedOnEngineFrame(false, true, kGameQueue, kGameQueue));

    // DLSS-G ON 250ms Present fallback on PresentThread: PresentQueue -> NEVER drain detached
    EXPECT(!ShouldDrainDetachedOnEngineFrame(true, true, kGameQueue, kPresentQueue));
    EXPECT(!ShouldDrainDetachedOnEngineFrame(true, true, 0, kPresentQueue));

    // Present with different queue than recorded game_submit_queue -> NEVER drain detached
    EXPECT(!ShouldDrainDetachedOnEngineFrame(true, false, kGameQueue, kPresentQueue));

    // DLSS-G OFF native Present on GameQueue -> drain detached
    EXPECT(ShouldDrainDetachedOnEngineFrame(true, false, kGameQueue, kGameQueue));

    // Startup before first game draw (single queue, not armed) -> drain detached
    EXPECT(ShouldDrainDetachedOnEngineFrame(true, false, 0, kGameQueue));
}

void TestGameExecuteDirectDrainGate()
{
    constexpr uint64_t kGameQueue = 0x6F462810ull;
    constexpr uint64_t kPresentQueue = 0x72477630ull;
    constexpr uint32_t kRhiTid = 1440u;
    constexpr uint32_t kPresentTid = 1444u;

    // Resonator menu / UI / 250ms fallback: queued detached textures drain directly on GameQueue + RHIThread
    EXPECT(ShouldDrainDetachedOnGameExecute(true, true, kGameQueue, kGameQueue, kRhiTid, kRhiTid));

    // Steady state (nothing queued) -> skip immediately
    EXPECT(!ShouldDrainDetachedOnGameExecute(false, true, kGameQueue, kGameQueue, kRhiTid, kRhiTid));

    // Non-DIRECT queue (e.g. Copy / Compute) -> never drain
    EXPECT(!ShouldDrainDetachedOnGameExecute(true, false, kGameQueue, kGameQueue, kRhiTid, kRhiTid));

    // PresentQueue or unknown game queue -> never drain
    EXPECT(!ShouldDrainDetachedOnGameExecute(true, true, kGameQueue, kPresentQueue, kRhiTid, kRhiTid));
    EXPECT(!ShouldDrainDetachedOnGameExecute(true, true, 0, kGameQueue, kRhiTid, kRhiTid));

    // Wrong thread or unknown submit thread -> never drain
    EXPECT(!ShouldDrainDetachedOnGameExecute(true, true, kGameQueue, kGameQueue, kRhiTid, kPresentTid));
    EXPECT(!ShouldDrainDetachedOnGameExecute(true, true, kGameQueue, kGameQueue, 0, kRhiTid));
}

void TestTicketLifecycleAndPublishGate()
{
    DetachedTicketTable table;
    const void* tex_a = reinterpret_cast<const void*>(0x1000);
    const void* tex_b = reinterpret_cast<const void*>(0x2000);
    const void* tex_c = reinterpret_cast<const void*>(0x3000);

    EXPECT(table.Size() == 0);
    EXPECT(table.UnreadyCount() == 0);
    EXPECT(table.Query(tex_a) == UploadTicketState::NotTracked);
    EXPECT(!table.IsUnready(tex_a));

    // Queued -> hidden, cannot publish
    table.MarkQueued(tex_a);
    EXPECT(table.Size() == 1);
    EXPECT(table.UnreadyCount() == 1);
    EXPECT(table.IsUnready(tex_a));
    EXPECT(IsTicketPendingGpu(table.Query(tex_a)));
    EXPECT(!CanPublishDeferredTexture(5, 5, true, table.Query(tex_a)));

    // InFlight -> still hidden, cannot publish
    table.MarkInFlight(tex_a);
    EXPECT(table.UnreadyCount() == 1);
    EXPECT(table.IsUnready(tex_a));
    EXPECT(IsTicketPendingGpu(table.Query(tex_a)));
    EXPECT(!CanPublishDeferredTexture(5, 5, true, table.Query(tex_a)));

    // Completed -> ready, can publish only for matching gen and loaded catalog
    EXPECT(table.MarkCompleted(tex_a));
    EXPECT(!table.MarkCompleted(tex_a)); // idempotent
    EXPECT(table.UnreadyCount() == 0);
    EXPECT(!table.IsUnready(tex_a));
    EXPECT(!IsTicketPendingGpu(table.Query(tex_a)));
    EXPECT(CanPublishDeferredTexture(5, 5, true, table.Query(tex_a)));
    EXPECT(!CanPublishDeferredTexture(4, 5, true, table.Query(tex_a)));
    EXPECT(!CanPublishDeferredTexture(5, 5, false, table.Query(tex_a)));

    // Failed -> remains unready, not pending GPU (so callers don't spin), cannot publish
    table.MarkQueued(tex_b);
    table.MarkInFlight(tex_b);
    table.MarkFailed(tex_b);
    EXPECT(table.UnreadyCount() == 1);
    EXPECT(table.IsUnready(tex_b));
    EXPECT(!IsTicketPendingGpu(table.Query(tex_b)));
    EXPECT(!CanPublishDeferredTexture(5, 5, true, table.Query(tex_b)));

    // Stale erase on Queued and Failed cleanly updates UnreadyCount and Size
    table.MarkQueued(tex_c);
    EXPECT(table.Size() == 3);
    EXPECT(table.UnreadyCount() == 2);
    EXPECT(table.Erase(tex_c));
    EXPECT(table.Size() == 2);
    EXPECT(table.UnreadyCount() == 1);
    EXPECT(table.Erase(tex_b));
    EXPECT(table.Size() == 1);
    EXPECT(table.UnreadyCount() == 0);
    EXPECT(table.Erase(tex_a));
    EXPECT(table.Size() == 0);
    EXPECT(table.UnreadyCount() == 0);

    // Clear resets everything
    table.MarkQueued(tex_a);
    table.Clear();
    EXPECT(table.Size() == 0);
    EXPECT(table.UnreadyCount() == 0);
}

} // namespace

int main()
{
    TestLaneClassification();
    TestRingAndListDrainIsolation();
    TestEngineFrameQueueGate();
    TestGameExecuteDirectDrainGate();
    TestTicketLifecycleAndPublishGate();
    std::printf("OK: test_tex_upload_isolation\n");
    return 0;
}
