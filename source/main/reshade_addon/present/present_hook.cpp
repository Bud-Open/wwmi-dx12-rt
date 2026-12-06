// The present path: the frame's own bookkeeping, the [Present] command list, and everything that
// only makes sense once per frame. See present_parts.h.
#include "../addon_common.h"
#include "../instrumentation/removal_pin.h"
#include "../addon_core.h"
#include "../mods/claim_state.h"
#include "../instrumentation/occlusion_probe.h"
#include "../hooks/resource_tracker.h"
#include "present_parts.h"
#include "../instrumentation/uav_observe.h"
#include "../instrumentation/device_watch.h"
#include "../config.h"     // g_skip_engine_tick (A9)
#include "../ui/overlay.h" // DrawStoppedNotice
#include "../instrumentation/hot_path.h"
#include "../instrumentation/perf_monitor.h"
#include "../hud/uid_hide.h"
#include "../textures/tex_replace.h"
#include "../textures/tex_budget.h"
#include "../textures/tex_encode.h"
#include "../textures/tex_defer.h"

#include "rt_pack_frame.h"
#include "pack-frame.inc"

static bool GameKeyDown(int vk)
{
    DWORD pid = 0;
    if (HWND fg = GetForegroundWindow()) GetWindowThreadProcessId(fg, &pid);
    const bool mods = ((GetAsyncKeyState(VK_SHIFT) | GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU)) & 0x8000) != 0;
    return pid == GetCurrentProcessId() && !mods && (GetAsyncKeyState(vk) & 0x8000) != 0;
}

static std::atomic<swapchain*> g_step_sc{ nullptr };

static void FrameStep(command_queue* queue, swapchain* sc, bool at_present);

void on_present_body(command_queue* queue, swapchain* sc)
{
    std::vector<UavObserve::Event> observed; unsigned overflow=0;
    if (UavObserve::g_probe.take(UavObserve::now_ms(),observed,overflow)) {
        unsigned unknown=0; for (const auto& e : observed) if(e.kind==1 && (!(e.f&1) || !(e.f>>32) || e.d==UINT64_MAX)) ++unknown;
        logger::probe("UAVOBS begin count=%zu overflow=%u unknown=%u budget_exhausted=%u status=%s (CPU event reconstruction only)", observed.size(),overflow,unknown,observed.size()==512,(overflow||unknown||observed.size()==512) ? "incomplete" : "bounded_event_observation");
        for (const auto& e : observed) { if(e.kind==1) logger::probe("UAVOBS view_status=%s", (e.f&1) ? "event_observed" : "unknown"); logger::probe("UAVOBS kind=%u frame=%u tid=%u ms=%llu a=%llx b=%llx c=%llx d=%llx e=%llx f=%llx owner=%d instance=%llx instance_generation=%llu generation_status=%s",e.kind,e.frame,e.tid,(unsigned long long)e.time,(unsigned long long)e.a,(unsigned long long)e.b,(unsigned long long)e.c,(unsigned long long)e.d,(unsigned long long)e.e,(unsigned long long)e.f,e.owner,(unsigned long long)e.instance,(unsigned long long)e.instance_generation,e.instance_generation ? "event_observed" : "unknown"); }
        logger::probe("UAVOBS end");
    }
    HotPath::FrameEnd();
    g_perf.FrameEnd();
#ifdef WWMI_DEBUG
    {
        static LARGE_INTEGER s_freq{};
        static LARGE_INTEGER s_last{};
        LARGE_INTEGER        now;
        QueryPerformanceCounter(&now);
        if (!s_freq.QuadPart) QueryPerformanceFrequency(&s_freq);
        const double ms = s_last.QuadPart ? (double)(now.QuadPart - s_last.QuadPart) * 1000.0 / (double)s_freq.QuadPart : 0.0;
        if (ms >= 100.0) logger::write("FRAME-SLOW f=%u: %.0f ms since the previous present", (unsigned)g_frame_id, ms);
        s_last = now;
    }
#endif
    PROF(PROF_Present);
    const uint32_t me = GetCurrentThreadId();
    g_presenter_tid.store(me, std::memory_order_relaxed);
    g_present_queue.store(reinterpret_cast<void*>(queue->get_native()), std::memory_order_relaxed);
    g_step_sc.store(sc, std::memory_order_release);
    {
        const resource_desc bbd = sc->get_device()->get_resource_desc(sc->get_current_back_buffer());
        g_bb_width.store(bbd.texture.width, std::memory_order_relaxed);
        g_bb_height.store(bbd.texture.height, std::memory_order_relaxed);
    }
    // Presents from another thread than the game's (frame generation): the game's thread steps at its own frame end, and
    // a present steps only when no frame end came for a while, and then only after the game drew.
    const uint32_t game_tid = g_game_submit_tid.load(std::memory_order_relaxed);
    const bool     other_thread = g_frame_end_step && game_tid && game_tid != me;
    g_frame_end_armed.store(other_thread, std::memory_order_relaxed);
    {
        static bool s_other = false;
        if (other_thread != s_other) {
            s_other = other_thread;
            logger::write("FRAMESTEP: presents come from %s thread -- the per-frame step runs at %s", other_thread ? "another" : "the game's",
                other_thread ? "the game's frame end" : "the present");
        }
    }
    // A frame the step already ran for at its end (presents just moved to the game's thread) gets only the redraw.
    const bool stepped_at_end = g_frame_end_stepped.exchange(false, std::memory_order_relaxed);
    const bool step = other_thread
        ? GetTickCount64() - g_frame_end_step_ms.load(std::memory_order_relaxed) >= 250 &&
            g_game_frame_submitted.exchange(false, std::memory_order_relaxed)
        : !stepped_at_end;
#ifdef WWMI_DEBUG
    if (g_present_log_left.load(std::memory_order_relaxed) > 0) {
        static LARGE_INTEGER s_last{};
        LARGE_INTEGER        now;
        LARGE_INTEGER        freq;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&freq);
        const double dt = s_last.QuadPart ? (double)(now.QuadPart - s_last.QuadPart) * 1000.0 / (double)freq.QuadPart : 0.0;
        s_last = now;
        g_present_log_qpc.store(now.QuadPart, std::memory_order_relaxed);
        std::string subs;
        {
            std::lock_guard l(g_present_log_mtx);
            g_present_log_bbs.clear();
            for (uint32_t i = 0; i < sc->get_back_buffer_count(); ++i) g_present_log_bbs.push_back(sc->get_back_buffer(i).handle);
            for (const PresentLogSubmitter& s : g_present_log_subs) {
                char e[96];
                snprintf(e, sizeof(e), " %u/%llx:%u%s@%.2f", s.tid, (unsigned long long)s.queue, s.lists, s.claimed ? "c" : "",
                    (double)(now.QuadPart - s.last_qpc) * 1000.0 / (double)freq.QuadPart);
                subs += e;
            }
            g_present_log_subs.clear();
        }
        logger::report("PRESENTLOG f=%u tid=%lu dt=%.2f ms step=%d draws=%u execs=%u claimed=%u bb=%u queue=%p swapchain=%p bbres=%llx subs=%s",
            g_frame_id, GetCurrentThreadId(), dt, (int)step, g_present_log_draws.exchange(0), g_present_log_execs.exchange(0),
            g_draw_replace_count.n.load(), sc->get_current_back_buffer_index(), (void*)queue->get_native(),
            (void*)sc->get_native(), (unsigned long long)sc->get_current_back_buffer().handle, subs.c_str());
        if (g_present_log_left.fetch_sub(1) == 1) logger::report("PRESENTLOG: done");
    }
#endif
    if (g_rt_blocked || g_faulted) {
        static ULONGLONG s_notice_until = 0;
        static bool      s_notice_registered = false;
        if (!g_addon_disabled) SetAddonDisabled(true);
        const bool need_notice = g_faulted || !RtPackFrameActive();
        if (need_notice) {
            if (!s_notice_until) {
                reshade::register_overlay("OSD", DrawStoppedNotice);
                s_notice_registered = true;
                s_notice_until = GetTickCount64() + 60000;
            } else if (s_notice_registered && GetTickCount64() > s_notice_until) {
                reshade::unregister_overlay("OSD", DrawStoppedNotice);
                s_notice_registered = false;
                s_notice_until = ~0ull;
            }
        } else if (s_notice_registered) {
            reshade::unregister_overlay("OSD", DrawStoppedNotice);
            s_notice_registered = false;
            s_notice_until = ~0ull;
        }
    }
    { // Emit one-shot mode transition into the lightweight always-on session log.
        static int s_last_mode = -1;
        const int  mode = g_rt_blocked ? (RtPackFrameActive() ? 2 : 1) : 0;
        if (mode != s_last_mode) {
            s_last_mode = mode;
            const char* name = (mode == 2) ? "rt-hybrid(rt_pack=1)"
                : (mode == 1)              ? "rt-blocked(rt_pack=0)"
                                           : "non-rt";
            ::logger::event("SESSION mode=%s", name);
        }
    }
    { // F6 (no modifiers) toggles A1. Polled before the bypass return below, so it also turns the addon back on.
        extern std::atomic<bool> g_rt_user_disabled;
        static bool s_f6 = false;
        const bool  f6 = GameKeyDown(VK_F6);
        if (f6 && !s_f6) {
            if (g_faulted) {
                ::logger::critical_event("HOTKEY: F6 ignored (g_faulted=1)");
            } else if (g_rt_blocked) {
                if (RtPackFrameActive()) {
                    const bool next = !g_rt_user_disabled.load(std::memory_order_acquire);
                    g_rt_user_disabled.store(next, std::memory_order_release);
                    ::logger::critical_event("HOTKEY: F6 RT mods %s", next ? "DISABLED" : "ENABLED");
                } else {
                    ::logger::critical_event("HOTKEY: F6 ignored (g_rt_blocked=1 rt_pack_active=0)");
                }
            } else {
                const bool next = !g_addon_disabled.load(std::memory_order_acquire);
                SetAddonDisabled(next);
                ::logger::critical_event("HOTKEY: F6 non-RT addon %s", next ? "DISABLED" : "ENABLED");
            }
        }
        s_f6 = f6;
    }
    { // F10 (no modifiers) triggers unified RT + non-RT mod & ini hot-reload at the next frame boundary.
        static bool s_f10 = false;
        const bool  f10 = GameKeyDown(VK_F10);
        if (f10 && !s_f10) {
            if (g_faulted) {
                ::logger::critical_event("HOTKEY: F10 ignored (g_faulted=1)");
            } else if (g_rt_blocked && !RtPackFrameActive()) {
                ::logger::critical_event("HOTKEY: F10 ignored (g_rt_blocked=1 rt_pack_active=0)");
            } else if (g_addon_disabled && !RtPackFrameActive()) {
                ::logger::critical_event("HOTKEY: F10 ignored (non-RT addon disabled)");
            } else {
                wwmi::present_reload::RequestReload(wwmi::catalog_reload::Trigger::HotkeyF10);
            }
        }
        s_f10 = f10;
    }
    VerboseTick();
    if (wwmi::uid_hide_policy::ShouldNoteUidBackBuffer(
            g_hide_uid || g_hide_coords.load(std::memory_order_relaxed),
            g_addon_disabled.load(std::memory_order_relaxed), RtPackFrameActive(),
            g_faulted.load(std::memory_order_relaxed)))
        g_uid_hide.NoteBackBuffer(sc);
    if (g_addon_disabled) {
        if (RtPackFrameActive()) {
            // The opt-in input clock is a true Present, not the FG
            // fallback that may run the engine at game FrameEnd.
            if (RtSlotSequencePresentDue()) {
                std::lock_guard frame_lock(EngineFrameMutex());
                if (RtPackDirectSwapchain(queue,sc)) RtSlotSequenceGamePresent();
            }
            if (step) RtPackWorldFrame(queue,sc,true);
            else if (!g_skip_engine_tick && RtPackDirectSwapchain(queue,sc)) EngineRedrawTick(queue,sc);
        }
        return;
    }
#ifdef WWMI_DEBUG
    { // Numpad 7: the per-frame step at the game's frame end (frame generation) or at every present, as 2026.10.2
        static bool s_np7 = false;
        const bool  np7 = GameKeyDown(VK_NUMPAD7);
        if (np7 && !s_np7) {
            g_frame_end_step = !g_frame_end_step;
            logger::write("HOTKEY: per-frame step at the game's frame end = %d", (int)g_frame_end_step);
        }
        s_np7 = np7;
    }
#endif
    RemovalPin::Check(g_d3d12_device, "Present");

    PresentQueueDiag(queue);
    if (!step) {
        if (!g_skip_engine_tick) EngineRedrawTick(queue, sc);
        return;
    }
    FrameStep(queue, sc, true);
}

// The per-frame step, once per game frame: at a present on the game's own thread, or at the game's frame end on its
// thread (at_present = false), where [Present]'s draws to the back buffer are left to the presents' redraw.
static void FrameStep(command_queue* queue, swapchain* sc, bool at_present)
{
    std::lock_guard frame_lock(EngineFrameMutex());
    wwmi::catalog_reload::CatalogReloadScope reload_scope(RtBeginCatalogReload, RtEndCatalogReload);
    wwmi::catalog_reload::Trigger            reload_trig = wwmi::catalog_reload::Trigger::None;
    const auto                               reload_t0 = std::chrono::steady_clock::now();
    bool                                     did_reload = false;
    PortProbeTick(queue, sc);
    ConfigWatchTick();
    UpdateSkinBand(); // keep the skin-pool VA band tracking the learned char VB0s (auto re-derive across patches)
    SeedHeartbeat();
    // Unified F10 / overlay hot-reload runs on the render thread at the frame boundary under CatalogReloadScope.
    if (wwmi::present_reload::TakeReloadRequest(&reload_trig)) {
        logger::critical_event("WWMI-LOAD phase=hot-reload-begin mode=non-rt trigger=%s frame=%u existing_mods=%zu",
            wwmi::catalog_reload::TriggerName(reload_trig), g_frame_id, g_geomods.size());
        reload_scope.Enter();
        wwmi::present_reload::FlushAndClearModCatalog(queue, /*unstamp_game_heaps*/ true);
        ReloadAddonIniConfig();
        PortApi::RequestReload();
        if (g_skip_engine_tick) PortApi::ProcessPendingReload();
        did_reload = true;
    }
    ModLoader::Tick();
    if (!g_skip_engine_tick) EngineFrameTick(queue, sc, at_present);
    {
        static unsigned s_prepared_gen = ~0u;
        const unsigned  cur_gen = PortApi::LoadGeneration();
        if (s_prepared_gen != cur_gen) {
            if (!g_geomods.empty()) {
                reload_scope.Enter();
                wwmi::present_reload::FlushAndClearModCatalog(queue, /*unstamp_game_heaps*/ true);
                did_reload = true;
            }
            g_geom_loaded = false;
            s_prepared_gen = cur_gen;
        }
    }
    {
        const bool detached_done = MigotoPort::PollDetachedUploadCompletions();
        const bool deferred_pub = g_tex_defer.PublishReady();
        if (detached_done || deferred_pub) RtMarkHybridNamedSrvPending();
    }
    StartRemovalWatchdog(sc);
    g_buffer_reloc.Sweep(sc->get_device());
    ModTexturesTick();
    g_tex_replace.Tick((ID3D12CommandQueue*)queue->get_native());
    g_tex_budget.Tick();
    g_tex_encode.Tick((ID3D12CommandQueue*)queue->get_native());
    g_tex_encoder.Tick();
    if (g_wwmi_geom) {
        static int s_gl = 0;
        uint32_t   gc = g_wwmi_geom_count.load();
        if (s_gl < 5) {
            s_gl++;
            logger::write("WwmiGeom: M4 ini-geometry drew %u direct-comp sub-draws this frame", gc);
        }
    }
    g_draw_replace_count.Roll();
    g_port_sect_runs.Roll();
    g_port_sect_nocb.Roll();
    g_port_fellback_count.Roll();
    for (GeoMod& gm : g_geomods) {
        gm.replaced.Roll();
        gm.skip_orig.Roll();
        gm.sect_runs.Roll();
    }
    const uint32_t texinj_last = g_tex_inject_count.exchange(0);
    g_global_tex_count.store(0);
    g_tex_lineage_count.store(0);
    g_wwmi_geom_count.store(0);
    g_custom_blend_count.store(0);
    g_custom_blend_bound_count.store(0);
    {
        std::lock_guard l(g_char_skel_mtx);
        g_frame_skel.clear();
    } // per-frame skeleton scope (LOD-pin)
    {
        std::lock_guard l(g_skincache_mtx);
        g_char_bone_va.clear();
    } // per-frame bone-arena scope (POOLDRAW boneNear)
    {
        PROF(PROF_DrainTexHash);
        DrainTexReadback();
    } // hash streamed char textures (source-mip0 copies appended on the game's copy list)
    ++g_frame_id; // new frame -> allow re-capturing each component's native bones once
    g_sections_this_frame.store(0, std::memory_order_relaxed);

    Heartbeat(texinj_last);
    // ARMED-DIAGNOSTIC COUNTDOWN, centrally: "run for N frames then stop" budgets set by overlay buttons.
    g_occl.PresentTick();
    {
        int t = g_vbdiag_frames.load(std::memory_order_relaxed);
        if (t > 0) {
            g_vbdiag_frames.store(t - 1, std::memory_order_relaxed);
            if (t == 1) logger::write("VBDIAG: capture window closed");
        }
    }
    if (g_infoq) DrainDebugLayer("frame");
    HealthHeartbeat();
    {
        int r = g_shadow_recog_watch.load(std::memory_order_relaxed);
        if (r > 0) g_shadow_recog_watch.store(r - 1, std::memory_order_relaxed);
    }
    {
        extern std::atomic<int> g_tex_flicker_watch; // B4, same rule: a budget that actually expires
        int                     f = g_tex_flicker_watch.load(std::memory_order_relaxed);
        if (f > 0) g_tex_flicker_watch.store(f - 1, std::memory_order_relaxed);
    }
    LoadGeometryMods();
    PROF(PROF_PresTail); // on_present's tail: shapekey / ibhash drain / diag
    SkRefreshModHashes();
    const bool was_reloading = reload_scope.Active();
    reload_scope.Leave();
    if (did_reload || was_reloading) {
        TexRetryMissed("F10 hot reload");
        logger::critical_event("WWMI-LOAD phase=hot-reload-done mode=non-rt trigger=%s gen=%u mods=%zu comps=%zu ms=%.1f",
            wwmi::catalog_reload::TriggerName(reload_trig), PortApi::LoadGeneration(),
            g_geomods.size(), g_merged_comps.size(), logger::ms_since(reload_t0));
    }
    MigotoPort::SkCapDrain();
    {
        PROF(PROF_IbHashDrain);
        IbHash::DrainQueue();
    } // GPU IB-hash anchor: hash queued char IBs (bounded, cached) -- needed in prod too
    if (g_debug) {
        PROF(PROF_DiagPresent);
        DiagOnPresent(reinterpret_cast<ID3D12CommandQueue*>(queue->get_native()));
    }
    // Ticks the armed window and writes out once the GPU has run the copies. Never waits.
    MigotoPort::FrameAnalysisFrameEnd();
    if (g_debug && g_wwmi_parse.exchange(false)) {
        // Self-check: log every discovered geometry mod's parsed layout.
        for (auto& gm : g_geomods) WwmiMod::LogSelfCheck(gm.mod);
    }
}

static void FrameEndStep(command_queue* queue)
{
    swapchain* const sc = g_step_sc.load(std::memory_order_acquire);
    const bool pack_frame = RtPackFrameActive();
    if (!sc || ((!pack_frame) && (g_addon_disabled || g_rt_blocked)) || g_faulted) return;
    if (reinterpret_cast<ID3D12CommandQueue*>(queue->get_native())->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) return;
    if (!g_game_frame_submitted.exchange(false, std::memory_order_relaxed)) return;
    g_frame_end_step_ms.store(GetTickCount64(), std::memory_order_relaxed);
    g_frame_end_stepped.store(true, std::memory_order_relaxed);
#ifdef WWMI_DEBUG
    if (g_present_log_left.load(std::memory_order_relaxed) > 0)
        logger::report("FRAMEEND step f=%u tid=%lu queue=%p draws=%u", g_frame_id, GetCurrentThreadId(),
            (void*)queue->get_native(), g_frame_end_draws.exchange(0));
#endif
    if (pack_frame) RtPackWorldFrame(queue,sc,false);
    else FrameStep(queue, sc, false);
}

void FrameEndStepGuarded(command_queue* queue)
{
    WWMI_GUARD_BEGIN("frame end step")
    FrameEndStep(queue);
    WWMI_GUARD_END_VOID()
}

void FrameEndForgetSwapchain()
{
    g_step_sc.store(nullptr, std::memory_order_release);
}
