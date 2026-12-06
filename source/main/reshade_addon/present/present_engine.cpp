#include "rt_cpu_profile.hpp"
#include "tex_upload_policy.hpp"
#include "present_redraw_policy.hpp"
#include <dxgi1_4.h>
#include "../observation/binding_client/wwmi_binding_client.hpp"
// present_engine.cpp -- their engine's frame: the load probe on a new parse, and [Present] run with a command
// list of ours that is submitted on the game's queue. See present_parts.h.
#include "../addon_common.h"
#include "../mods/ib_hash.h"
#include "../mods/wwmi_runtime.h" // WwmiReadFile -- BufCopy.cso handed to the port
#include "../instrumentation/tex_timing.h"
#include "../instrumentation/removal_pin.h"
#include "../instrumentation/sk_ring.h"
#include "../addon_core.h"
#include "../mods/claim_state.h"
#include "../instrumentation/chain_trace.h"
#include "../instrumentation/gpu_timer.h"
#include "../instrumentation/hot_path.h"
#include "../mods/skeleton.h"
#include "../instrumentation/device_watch.h"
#include "../migoto/dx12_wrap.h" // BackBufferRestore -- the [Present] list leaves the back buffer as it found it
#include "../migoto/dx12_bridge.h"
#include "../../src/gpu_queue.h"
#include "../../src/gpu_progress.h"
#include "present_parts.h"
#include "../instrumentation/diagnostics.h"  // g_log_all_draws / g_texflip_arm -- Numpad 3
#include "../migoto/frame_analysis_driver.h" // FrameAnalysisArm -- Numpad 2
#include "../../src/fnv.h"                   // Fnv1a32 -- KEYGATE logs each namespace once

using namespace reshade::api;

struct PresentPass {
    static const UINT                                 kRing = 3;
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator>    alloc[kRing];
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> cl;
    Microsoft::WRL::ComPtr<ID3D12Fence>               fence;
    HANDLE                                            ev = nullptr;
    uint64_t                                          counter = 0;
    uint64_t                                          last_submitted = 0;
    uint64_t                                          slot_fence[kRing] = {};
    UINT                                              slot = 0;
    bool                                              ready = false;

    ID3D12Fence* Fence() const { return fence.Get(); }
    uint64_t     LastSubmittedValue() const { return last_submitted; }

    bool Init(ID3D12Device* dev)
    {
        if (ready) return true;
        if (!dev) return false;
        for (UINT i = 0; i < kRing; ++i)
            if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc[i]))))
                return false;
        wwmi::binding_client::OwnerRetiringBeforeReplacement(cl.Get(), 205);
        const HRESULT wwmi_create_hr = dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc[0].Get(), nullptr,
                IID_PPV_ARGS(&cl));
        wwmi::binding_client::ListCreatedAfter(cl.Get(), static_cast<int32_t>(wwmi_create_hr), 201);
        if (FAILED(wwmi_create_hr)) return false;
        // NAME IT: a DRED breadcrumb dump prints the list's debug name, and every node read '(unnamed)'.
        cl->SetName(L"wwmi PresentPass");
        wwmi::binding_client::CloseCommandList(cl.Get(), 202);
        if (FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return false;
        ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        ready = (ev != nullptr);
        return ready;
    }
    ID3D12GraphicsCommandList* Begin(bool wait_if_busy = true, bool profile_gpu = true)
    {
        if (!ready) return nullptr;
        slot = (UINT)(counter % kRing);
        const UINT64 required = slot_fence[slot];
        if (wait_if_busy) {
            rt_cpu::Scope wait(rt_cpu::present_wait);
            WaitForFence(fence.Get(), required, ev, 2000);
        }
        const UINT64 completed = fence->GetCompletedValue();
        if (completed == UINT64_MAX || completed < required) {
            if (wait_if_busy) {
                static std::atomic<bool> reported{ false };
                if (!reported.exchange(true)) { char note[160]; std::snprintf(note, sizeof(note), "RT-PRESENT slot=%u required=%llu completed=%llu", slot, (unsigned long long)required, (unsigned long long)completed); reshade::log::message(reshade::log::level::warning, note); }
            }
            return nullptr;
        }
        if (FAILED(alloc[slot]->Reset())) return nullptr;
        if (FAILED(wwmi::binding_client::ResetCommandList(cl.Get(), alloc[slot].Get(), static_cast<ID3D12PipelineState*>(nullptr), 203))) return nullptr;
        RemovalPin::OnReset(cl.Get()); // a native Reset: ReShade's reset_command_list does not fire for it
        MigotoPort::ListBuffersForget(cl.Get());
        if (profile_gpu) HotPath::GpuOwnListBegin(cl.Get());
        return cl.Get();
    }
    void DiscardOpen()
    {
        if (!ready || !cl) return;
        MigotoPort::ListBuffersForget(cl.Get());
        wwmi::binding_client::CloseCommandList(cl.Get(), 204);
    }
    HRESULT Submit(ID3D12CommandQueue* game_queue)
    {
        last_submitted = 0;
        if (!ready || !game_queue) return E_POINTER;
        rt_cpu::Scope submit(rt_cpu::present_submit);
        HotPath::GpuOwnListEnd(cl.Get(), game_queue);
        MigotoPort::ListBuffersToCommon(cl.Get());
        const HRESULT hr = wwmi::binding_client::CloseCommandList(cl.Get(), 204);
        if (FAILED(hr)) return hr;
        if (game_queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) { // a graphics list there removes the device
            static std::atomic<bool> once{ false };
            if (!once.exchange(true))
                logger::write("PRESENTPASS: not submitted -- queue %p is not a graphics queue (type %d)", (void*)game_queue,
                    (int)game_queue->GetDesc().Type);
            return E_INVALIDARG;
        }
        ID3D12CommandList* lists[] = { cl.Get() };
        RemovalPin::OnExecute(g_d3d12_device, cl.Get(), (int)D3D12_COMMAND_LIST_TYPE_DIRECT,
            (int)game_queue->GetDesc().Type, "present-pass submit");
        game_queue->ExecuteCommandLists(1, lists);
        const uint64_t next_val = counter + 1;
        const HRESULT  sig_hr = game_queue->Signal(fence.Get(), next_val);
        if (FAILED(sig_hr)) {
            logger::write("PRESENTPASS: Signal FAILED hr=%08lX queue=%p val=%llu",
                (unsigned long)sig_hr, (void*)game_queue, (unsigned long long)next_val);
            return sig_hr;
        }
        counter = next_val;
        slot_fence[slot] = next_val;
        last_submitted = next_val;
        IbHash::Submitted(fence.Get(), slot_fence[slot]); // the hash recorded into this list completes with it
        g_gpu_timer.FrameSubmitted(fence.Get(), slot_fence[slot], game_queue);
        HotPath::GpuFrameSubmitted(fence.Get(), slot_fence[slot], game_queue);
        return hr;
    }
};
static PresentPass g_present_pass;
static PresentPass g_frame_end_pass; // the step's list when it runs at the game's frame end, on the game's thread
static std::mutex  g_engine_frame_mtx;

namespace {
// Dedicated non-blocking GameQueue-only uploader for detached mod textures.
// Never acquires EngineLock or EngineFrameMutex, never issues cross-queue GPU Wait, and
// never touches PresentQueue or inline ring uploads. Runs directly on the game's
// RHIThread during ExecuteCommandLists whenever a detached upload is queued so
// menus/UI screens where DLSS-G pauses FrameEndStep never starve texture uploads.
struct DetachedUploadPass {
    static const UINT                                 kRing = 4;
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator>    alloc[kRing];
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> cl;
    Microsoft::WRL::ComPtr<ID3D12Fence>               fence;
    uint64_t                                          counter = 0;
    uint64_t                                          last_submitted = 0;
    uint64_t                                          slot_fence[kRing] = {};
    UINT                                              slot = 0;
    bool                                              ready = false;
    bool                                              shutdown = false;

    ID3D12Fence* Fence() const { return fence.Get(); }
    uint64_t     LastSubmittedValue() const { return last_submitted; }

    bool Init(ID3D12Device* dev)
    {
        if (shutdown) return false;
        if (ready) return true;
        if (!dev) return false;
        for (UINT i = 0; i < kRing; ++i)
            if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc[i]))))
                return false;
        wwmi::binding_client::OwnerRetiringBeforeReplacement(cl.Get(), 205);
        const HRESULT create_hr = dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc[0].Get(), nullptr,
            IID_PPV_ARGS(&cl));
        wwmi::binding_client::ListCreatedAfter(cl.Get(), static_cast<int32_t>(create_hr), 201);
        if (FAILED(create_hr)) return false;
        cl->SetName(L"wwmi DetachedTexUpload");
        wwmi::binding_client::CloseCommandList(cl.Get(), 202);
        if (FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return false;
        ready = true;
        return true;
    }

    ID3D12GraphicsCommandList* TryBegin()
    {
        if (shutdown || !ready) return nullptr;
        slot = (UINT)(counter % kRing);
        const UINT64 required = slot_fence[slot];
        const UINT64 completed = fence->GetCompletedValue();
        if (completed == UINT64_MAX || completed < required) return nullptr;
        if (FAILED(alloc[slot]->Reset())) return nullptr;
        if (FAILED(wwmi::binding_client::ResetCommandList(cl.Get(), alloc[slot].Get(),
                static_cast<ID3D12PipelineState*>(nullptr), 203)))
            return nullptr;
        RemovalPin::OnReset(cl.Get());
        return cl.Get();
    }

    void DiscardOpen()
    {
        if (cl) wwmi::binding_client::CloseCommandList(cl.Get(), 204);
    }

    HRESULT Submit(ID3D12CommandQueue* game_queue)
    {
        last_submitted = 0;
        if (shutdown || !ready || !game_queue) return E_POINTER;
        const HRESULT hr = wwmi::binding_client::CloseCommandList(cl.Get(), 204);
        if (FAILED(hr)) return hr;
        if (game_queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) return E_INVALIDARG;
        ID3D12CommandList* lists[] = { cl.Get() };
        RemovalPin::OnExecute(g_d3d12_device, cl.Get(), (int)D3D12_COMMAND_LIST_TYPE_DIRECT,
            (int)game_queue->GetDesc().Type, "detached-upload submit");
        game_queue->ExecuteCommandLists(1, lists);
        const uint64_t next_val = counter + 1;
        const HRESULT  sig_hr = game_queue->Signal(fence.Get(), next_val);
        if (FAILED(sig_hr)) {
            logger::write("DETACHED-UPLOAD: Signal FAILED hr=%08lX queue=%p val=%llu",
                (unsigned long)sig_hr, (void*)game_queue, (unsigned long long)next_val);
            return sig_hr;
        }
        counter = next_val;
        slot_fence[slot] = next_val;
        last_submitted = next_val;
        return S_OK;
    }

    void Shutdown()
    {
        shutdown = true;
        ready = false;
        wwmi::binding_client::OwnerRetiringBeforeReplacement(cl.Get(), 205);
        cl.Reset();
        for (UINT i = 0; i < kRing; ++i) alloc[i].Reset();
        fence.Reset();
    }
};

static DetachedUploadPass g_detached_upload_pass;
static std::mutex         g_detached_upload_pass_mtx;

static void DrainDetachedUploadsOnGameQueueBody(command_queue* queue)
{
    if (!MigotoPort::HasQueuedDetachedUploads()) return;
    if (!queue || !g_d3d12_device || g_faulted.load(std::memory_order_relaxed)) return;
    auto* const q12 = reinterpret_cast<ID3D12CommandQueue*>(queue->get_native());
    if (!q12) return;
    const bool is_direct = (q12->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT);
    if (!wwmi::tex_upload_policy::ShouldDrainDetachedOnGameExecute(
            true, is_direct,
            g_game_submit_queue.load(std::memory_order_relaxed),
            reinterpret_cast<uint64_t>(q12),
            g_game_submit_tid.load(std::memory_order_relaxed),
            GetCurrentThreadId()))
        return;

    std::unique_lock<std::mutex> lk(g_detached_upload_pass_mtx, std::try_to_lock);
    if (!lk.owns_lock()) return;
    if (!MigotoPort::HasQueuedDetachedUploads()) return;
    if (!g_detached_upload_pass.Init(g_d3d12_device)) return;
    ID3D12GraphicsCommandList* const cl = g_detached_upload_pass.TryBegin();
    if (!cl) return;
    if (!MigotoPort::FlushDetachedUploadsOnly(cl)) {
        g_detached_upload_pass.DiscardOpen();
        return;
    }
    const HRESULT hr = g_detached_upload_pass.Submit(q12);
    if (SUCCEEDED(hr) && g_detached_upload_pass.Fence() && g_detached_upload_pass.LastSubmittedValue() > 0)
        MigotoPort::CommitDetachedUploadsOnFence(cl, g_detached_upload_pass.Fence(), g_detached_upload_pass.LastSubmittedValue());
    else
        MigotoPort::AbortRecordedDetachedUploads(cl);
}
} // namespace

void DrainDetachedUploadsOnGameQueue(command_queue* queue)
{
    WWMI_GUARD_BEGIN("detached upload drain")
    DrainDetachedUploadsOnGameQueueBody(queue);
    WWMI_GUARD_END_VOID()
}

void ShutdownDetachedUploadPass()
{
    std::lock_guard<std::mutex> lk(g_detached_upload_pass_mtx);
    g_detached_upload_pass.Shutdown();
}

std::mutex& EngineFrameMutex()
{
    return g_engine_frame_mtx;
}

void PortProbeTick(command_queue* queue, swapchain* sc)
{
    static bool     s_port_tried = false;
    static unsigned s_port_built_for = ~0u;
    const unsigned  cur_gen = PortApi::LoadGeneration();
    if (!s_port_tried || s_port_built_for != cur_gen) {
        s_port_tried = true;
        s_port_built_for = cur_gen;
        auto* dev12 = (ID3D12Device*)sc->get_device()->get_native();
        auto* q12 = (ID3D12CommandQueue*)queue->get_native();
        PortApi::SetFrameContext(dev12, nullptr, q12, 0, 0,
            DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN,
            nullptr, D3D12_RESOURCE_STATE_COMMON, nullptr);
        const bool ok = PortApi::Load(g_wwmi_dir.c_str());
        {
            const auto cso = WwmiReadFile((g_cso_dir + L"\\BufCopy.cso").c_str());
            if (cso.empty())
                logger::write("BUFCOPY: BufCopy.cso missing -- buffer copies stay CopyResource");
            else
                MigotoPort::SetBufCopyShader(cso.data(), cso.size());
        }
        const PortApi::Stats st = PortApi::GetStats();
        logger::write("PORT-PROBE: Load()=%d  command_lists=%zu custom_shaders=%zu resources=%zu "
                      "texture_overrides=%zu shader_overrides=%zu ini_params=%d",
            (int)ok, st.command_lists, st.custom_shaders, st.custom_resources,
            st.texture_overrides, st.shader_overrides, st.ini_params);
        logger::write("PORT-PROBE: mod tree came from d3dx.ini's include_recursive");

        {
            wchar_t v[64] = {};
            if (PortApi::GetSectionValue(L"Rendering", L"allow_buffer_resize", v, std::size(v)) && v[0]) {
                g_allow_buffer_resize = (wcstol(v, nullptr, 10) != 0);
                logger::write("BUFRESIZE: d3dx.ini [Rendering] allow_buffer_resize = %ls -> %s", v,
                    g_allow_buffer_resize ? "relocating" : "binding the game's buffer as-is");
            } else {
                logger::write("BUFRESIZE: d3dx.ini states no allow_buffer_resize -- keeping the built-in "
                              "default (%d). NOT an error, but it means the ini is not driving this.",
                    (int)g_allow_buffer_resize);
            }
        }
        {
            std::lock_guard<std::mutex> l(g_buf_resize_mtx);
            g_buf_resize.clear();
        }
        PortApi::ForEachBufferResize(
            [](unsigned hash, unsigned stride, unsigned count, const wchar_t* section, void*) {
                {
                    std::lock_guard<std::mutex> l(g_buf_resize_mtx);
                    g_buf_resize[hash] = BufResize{ stride, count };
                }
                if (logger::enabled(1))
                    logger::write("BUFRESIZE: %08x -> %u x %u = %llu B   [%ls]",
                        hash, count, stride,
                        (unsigned long long)stride * count, section);
            },
            nullptr);
        {
            std::lock_guard<std::mutex> l(g_buf_resize_mtx);
            logger::write("BUFRESIZE: %zu buffer(s) declare a resize. allow_buffer_resize honoured=%d "
                          "(0 = we still bind the game's vanilla-sized buffer)",
                g_buf_resize.size(), (int)g_allow_buffer_resize);
        }
    }
}

struct RtForegroundSample { HWND window=nullptr; DWORD pid=0; };

// Preserve the engine's process-focus/size rule and return that same read for the passive field log.
static RtForegroundSample GameClient(float& rw, float& rh, bool& focused)
{
    static HWND s_game_hwnd = nullptr;
    RtForegroundSample sample{ GetForegroundWindow() };
    if (sample.window) {
        GetWindowThreadProcessId(sample.window, &sample.pid);
        if (sample.pid == GetCurrentProcessId()) {
            focused = true;
            s_game_hwnd = sample.window;
        } // latch it while we can
    }
    if (!s_game_hwnd) { // never focused yet (launched to background): find our own top-level window
        struct E {
            DWORD pid;
            HWND  hit;
        } e{ GetCurrentProcessId(), nullptr };
        EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            auto* s = (E*)lp;
            DWORD p = 0;
            GetWindowThreadProcessId(h, &p);
            if (p == s->pid && GetWindow(h, GW_OWNER) == nullptr && IsWindowVisible(h)) { s->hit = h; return FALSE; }
            return TRUE; }, (LPARAM)&e);
        s_game_hwnd = e.hit;
    }
    if (s_game_hwnd) {
        RECT rc;
        if (GetClientRect(s_game_hwnd, &rc) && rc.right > 0 && rc.bottom > 0) {
            rw = (float)rc.right;
            rh = (float)rc.bottom; // valid focused OR not
        }
    }
    return sample;
}

static void* ReadSwapchainProxy(IDXGISwapChain3* native)
{
    // Existing DXGISwapChain private-data identity. Read as a token only;
    // Streamline can report this proxy instead of the native swapchain.
    static constexpr GUID key{0x1f445f9f,0x9887,0x4c4c,{0x90,0x55,0x4e,0x3b,0xad,0xaf,0xcc,0xa8}};
    void* proxy=nullptr;
    UINT bytes=sizeof(proxy);
    return native && native->GetPrivateData(key,&bytes,&proxy)==S_OK && bytes==sizeof(proxy) ? proxy : nullptr;
}

// FrameStep already holds EngineFrameMutex. These are sampled Windows focus
// facts, not an app Present count, and do not change any input or FG policy.
static void ObservePresentFocus(swapchain* sc, HWND hwnd, RtForegroundSample sample, bool same_process)
{
    struct Window {
        IDXGISwapChain3* native;
        void* proxy;
        HWND hwnd;
        uint64_t start,last,gap;
        uint32_t foreground,background,unknown;
    };
    static Window window{};
    auto* native=reinterpret_cast<IDXGISwapChain3*>(sc->get_native());
    const auto now=GetTickCount64();
    if (!window.start || window.native!=native || window.hwnd!=hwnd)
        window={native,ReadSwapchainProxy(native),hwnd,now,now};
    window.gap=(std::max)(window.gap,now-window.last);
    window.last=now;
    if (!hwnd || !sample.window || !sample.pid) ++window.unknown;
    else if (!same_process) ++window.background;
    else if (sample.window==hwnd) ++window.foreground;
    else ++window.unknown;
    if (now-window.start<3000) return;
    const auto proxy=ReadSwapchainProxy(native);
    char line[320];
    std::snprintf(line,sizeof(line),"RT-PRESENT-FOCUS native=%p proxy=%p hwnd=%p start_tick_ms=%llu end_tick_ms=%llu foreground=%u background=%u unknown=%u max_gap_ms=%llu proxy_changed=%u",
        static_cast<void*>(native),window.proxy==proxy?proxy:nullptr,static_cast<void*>(hwnd),
        (unsigned long long)window.start,(unsigned long long)now,
        window.foreground,window.background,window.unknown,(unsigned long long)window.gap,unsigned(window.proxy!=proxy));
    reshade::log::message(reshade::log::level::info,line);
    window={native,proxy,hwnd,now,now};
}

void EngineRedrawTick(command_queue* queue, swapchain* sc)
{
    PROF(PROF_EngineTick);
    if (!g_wwmi_geom) return;
    float rw = 0;
    float rh = 0;
    bool  focused = false;
    GameClient(rw, rh, focused);
    std::lock_guard l(g_engine_frame_mtx);
    if (!g_present_pass.Init(g_d3d12_device)) return;
    ID3D12GraphicsCommandList* const present_cl = g_present_pass.Begin(/*wait_if_busy=*/false, /*profile_gpu=*/false);
    if (!present_cl) return;
    auto* const dev12 = (ID3D12Device*)sc->get_device()->get_native();
    auto* const q12 = (ID3D12CommandQueue*)queue->get_native();
    PortApi::SetFrameContext(dev12, present_cl, q12, (unsigned)rw, (unsigned)rh, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN,
        (ID3D12Resource*)sc->get_current_back_buffer().handle, D3D12_RESOURCE_STATE_PRESENT, nullptr);
    {
        MigotoPort::ScopedCommandListActivityTracker activity(present_cl);
        PortApi::PresentRedraw();
        if (wwmi::present_redraw_policy::ShouldFlushImmediateBeforeRedraw(
                activity.Snapshot(), g_present_flush_immediate_first))
            queue->flush_immediate_command_list();
        MigotoPort::FlushPendingUploads(present_cl, /*allow_detached_world=*/false);
        MigotoPort::BackBufferRestore(present_cl, D3D12_RESOURCE_STATE_PRESENT);
        if (wwmi::present_redraw_policy::ShouldSubmitRedrawList(activity.Snapshot())) {
            ID3D12CommandQueue* subq = q12;
            if (g_present_on_game_queue)
                if (const void* gq = g_claim_exec_queue.load(std::memory_order_relaxed))
                    subq = reinterpret_cast<ID3D12CommandQueue*>(const_cast<void*>(gq));
            g_present_pass.Submit(subq);
        } else {
            g_present_pass.DiscardOpen();
        }
    }
    PortApi::SetFrameContext(dev12, nullptr, q12, (unsigned)rw, (unsigned)rh, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN,
        nullptr, D3D12_RESOURCE_STATE_COMMON, nullptr);
}

void EngineFrameTick(command_queue* queue, swapchain* sc, bool bind_back_buffer)
{
    rt_cpu::Scope tick(rt_cpu::engine_tick);
    {
        PROF(PROF_EngineTick); // this block is the bulk of "Present(total)" -- our per-frame engine tick, NOT the game
        float rw = 0;
        float rh = 0;
        bool  focused = false;
        const auto foreground=GameClient(rw, rh, focused);
        ID3D12Resource* const bb12 = bind_back_buffer ? (ID3D12Resource*)sc->get_current_back_buffer().handle : nullptr;
        PresentPass&          pass = bind_back_buffer ? g_present_pass : g_frame_end_pass;

        {
            auto* dev12 = (ID3D12Device*)sc->get_device()->get_native();
            auto* q12 = (ID3D12CommandQueue*)queue->get_native();
            const auto hwnd=sc->get_hwnd();
            PortApi::SetGameWindow(hwnd);
            ObservePresentFocus(sc,static_cast<HWND>(hwnd),foreground,focused);
            PortApi::SetFrameContext(dev12, nullptr, q12, (unsigned)rw, (unsigned)rh,
                DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN,
                bb12, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr);
        }

        {
            static bool s_gate_installed = false;
            if (!s_gate_installed) {
                s_gate_installed = true;
                PortApi::SetKeyGate([](const wchar_t* ns) -> bool {
                    { // Each namespace once, unconditionally: which namespace WWMI's own keys arrive under is
                        // what the block below has to match.
                        static std::mutex                   m;
                        static std::unordered_set<uint32_t> seen;
                        const uint32_t                      h = ns ? Fnv1a32(ns, wcslen(ns) * sizeof(wchar_t)) : 0u;
                        std::lock_guard                     l(m);
                        if (seen.insert(h).second)
                            logger::write("KEYGATE: first key press from namespace '%ls'", ns ? ns : L"(null)");
                    }
                    if (!ns || !*ns) return true;
                    if (_wcsicmp(ns, L"WWMIv1") == 0 || _wcsicmp(ns, L"Debugger") == 0) return false;
                    auto mit = g_ns_to_mod.find(ns);
                    if (mit == g_ns_to_mod.end()) return true; // unknown ns: fire, never swallow silently
                    const int md = mit->second;
                    return ModOnScreen(md);
                });
            }
        }

        ID3D12GraphicsCommandList* present_cl = nullptr;
        int                        present_gt = -1;
        void*                      present_hp = nullptr;
        const unsigned long long   own_draws_before = MigotoPort::OwnListDrawsIssued(); // X34
        if (g_wwmi_geom && pass.Init(g_d3d12_device)) {
            {
                PROF(PROF_ET_Begin);
                present_cl = pass.Begin();
            }
            if (present_cl) {
                g_gpu_timer.PresentTick(g_d3d12_device);
                HotPath::GpuTick();
                present_gt = g_gpu_timer.Begin(present_cl, GT_Present);
                present_hp = HotPath::GpuBracketBegin(present_cl, GT_Present);
                auto* dev12 = (ID3D12Device*)sc->get_device()->get_native();
                auto* q12 = (ID3D12CommandQueue*)queue->get_native();
                PortApi::SetFrameContext(dev12, present_cl, q12, (unsigned)rw, (unsigned)rh,
                    DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN,
                    bb12, D3D12_RESOURCE_STATE_PRESENT, nullptr);
            }
        }

        struct ChainProf {
            std::wstring ns;
            float        od_pre;
            float        sid_pre;
            float        od_mid = 0.f;
            float        sid_mid = 0.f;
        };
        std::vector<ChainProf> cp;
        const bool             cp_on = logger::enabled(1) && (g_frame_id % 300u == 2u);
        if (cp_on) {
            for (const GeoMod& gm : g_geomods) {
                if (gm.aux_skip_only) continue;
                const std::wstring& uns = gm.wcl_ns;
                if (uns.empty()) continue;
                if (PortApi::GetVarNs(uns.c_str(), L"mod_enabled", -1.f) != 1.f) continue;
                cp.push_back({ uns, PortApi::GetVarNs(uns.c_str(), L"object_detected", -1.f),
                    PortApi::GetVarNs(uns.c_str(), L"state_id", -1.f) });
            }
        }
        // H3: arm on request, then trace whole frames until the budget runs out.
        if (g_chaintrace_req.exchange(false)) {
            g_chaintrace_frames.store(10);
            g_chain_trace.Open();
            logger::write("CHAINTRACE armed for 10 frames -> wwmi_dx12_chain_trace.log");
        }
        if (g_chaintrace_frames.load() > 0) {
            g_chain_trace.SetFrame(g_frame_id);
            g_chain_trace.Vars("frame start (before [Present])");
        }

        StallWatchdogTick(focused);
        TexTiming::Tick(); // the heartbeat the stall watchdog watches (stall_watchdog.cpp)
#ifdef WWMI_DEBUG
        {
            static bool s_np0 = false;
            static bool s_np1 = false;
            static bool s_np2 = false;
            static bool s_np3 = false;
            static bool s_np4 = false;
            const bool  np4 = focused && (GetAsyncKeyState(VK_NUMPAD4) & 0x8000) != 0;
            if (np4 && !s_np4 && g_capture_mode) {
                logger::write("USER-MARK frame=%u (Numpad 4: texture load timing %s)", g_frame_id,
                    TexTiming::Armed() ? "stopped" : "started");
                if (TexTiming::Armed())
                    TexTiming::Stop();
                else
                    TexTiming::Arm(60.0);
            }
            s_np4 = np4;
            const bool np0 = focused && (GetAsyncKeyState(VK_NUMPAD0) & 0x8000) != 0;
            const bool np1 = focused && (GetAsyncKeyState(VK_NUMPAD1) & 0x8000) != 0;
            const bool np2 = focused && (GetAsyncKeyState(VK_NUMPAD2) & 0x8000) != 0;
            const bool np3 = focused && (GetAsyncKeyState(VK_NUMPAD3) & 0x8000) != 0;
            if (np0 && !s_np0) {
                g_capture_mode = !g_capture_mode;
                logger::write("CAPTURE MODE %s (Numpad 0) -- Numpad 1 = shapekey ring, 2 = G2 char dump, 3 = D10 draw log + "
                              "TEXFLIP, 4 = texture load timing (start/stop, 60 s max); each also writes a USER-MARK",
                    g_capture_mode ? "ON" : "OFF");
            }
            // The overlay's G2 / D10 from the keyboard, for moments the overlay cannot be opened (an ult, a cutscene).
            if (np2 && !s_np2 && g_capture_mode) {
                logger::write("USER-MARK frame=%u (Numpad 2: G2 char dump)", g_frame_id);
                MigotoPort::FrameAnalysisArm(1, /*char_only*/ true);
            }
            if (np3 && !s_np3 && g_capture_mode) {
                logger::write("USER-MARK frame=%u (Numpad 3: D10 draw log + TEXFLIP, TEXNOSWAP for 900 frames)", g_frame_id);
                g_log_all_draws.store(2);
                g_texflip_arm.store(8);
                ++g_texflip_gen;
                g_texnoswap_n.store(0);
                ++g_texnoswap_gen;
                g_texnoswap_arm.store(900);
            }
            s_np2 = np2;
            s_np3 = np3;
            if (np1 && !s_np1 && g_capture_mode) {
                static unsigned s_mark = 0;
                logger::write("USER-MARK #%u frame=%u (Numpad 1)", ++s_mark, g_frame_id);
                SkRing::Dump("Numpad 1");
            }
            s_np0 = np0;
            s_np1 = np1;
        }
#endif
        // WWMIv1 first_run & DX11 XXMI v1.3.3+ banner suppression now runs inside
        // PortApi::PresentPre() right after RunConstantsOnce() and before [Present] draws.
        {
            PROF(PROF_ET_Lists);
            {
                ID3D12CommandQueue* qs[3] = { (ID3D12CommandQueue*)queue->get_native(),
                    reinterpret_cast<ID3D12CommandQueue*>(const_cast<void*>(g_claim_exec_queue.load(std::memory_order_relaxed))),
                    reinterpret_cast<ID3D12CommandQueue*>(g_present_queue.load(std::memory_order_relaxed)) };
                GpuProgressTick((ID3D12Device*)sc->get_device()->get_native(), qs, 3);
            }
            PortApi::PresentPre(); // their [Present] pre pass
            if (focused) PortApi::TickInput();
            bool on_screen = false;
            for (GeoMod& gm : g_geomods) {
                if (gm.aux_skip_only) continue;
                gm.det_at_keys = gm.wcl_ns.empty() ? -1.f : PortApi::GetVarNs(gm.wcl_ns.c_str(), L"object_detected", -1.f);
                on_screen |= gm.det_at_keys > 0.f;
            }
            if (g_frame_id % 600u == 300u) TexPlacementReport();
            if (g_frame_id % 10u == 0u)
                for (GeoMod& gm : g_geomods)
                    if (!gm.aux_skip_only && gm.det_at_keys > 0.f) TexSnapshotSelections(gm.wcl_ns.c_str());
            static uint32_t s_held_retry_frame = 0;
            if (on_screen && g_frame_id - s_held_retry_frame >= 30) {
                s_held_retry_frame = g_frame_id;
                TexRetryMissed("a mod's object is on screen", true);
            }
            // Sampled between the passes: what the gate left behind.
            for (ChainProf& c : cp) {
                c.od_mid = PortApi::GetVarNs(c.ns.c_str(), L"object_detected", -1.f);
                c.sid_mid = PortApi::GetVarNs(c.ns.c_str(), L"state_id", -1.f);
            }
            PortApi::PresentPost(); // their [Present] post pass (e.g. WWMI `post $object_detected = 0`)
            if (g_sectex_watch.load(std::memory_order_relaxed) > 0) g_sectex_watch.fetch_sub(1, std::memory_order_relaxed);
            bool switched_on = false;
            for (GeoMod& gm : g_geomods) {
                const bool was = gm.geom_enabled;
                gm.geom_enabled = gm.wcl_ns.empty() || PortApi::GetVarNs(gm.wcl_ns.c_str(), L"mod_enabled", 1.f) != 0.f;
                if (gm.aux_skip_only) continue;
                switched_on |= !was && gm.geom_enabled;
                if (was && !gm.geom_enabled) {
                    TexUnstampSwitchedOff(gm.wcl_ns.c_str());
                    TexWatchSwitchedOff(gm.wcl_ns.c_str());
                }
            }
            if (switched_on) {
                TexWatchSwitchedOn();
                TexRetryMissed("a mod switched itself back on");
                if (g_debug) g_sectex_watch.store(3, std::memory_order_relaxed);
            }
        }
        if (present_cl)
            SkeletonChainDumpTick((ID3D12Device*)sc->get_device()->get_native(), present_cl,
                (ID3D12CommandQueue*)queue->get_native());
        if (present_cl)
            SkeletonDumpTick((ID3D12Device*)sc->get_device()->get_native(), present_cl,
                (ID3D12CommandQueue*)queue->get_native());

        for (const ChainProf& c : cp) {
            const float od_post = PortApi::GetVarNs(c.ns.c_str(), L"object_detected", -1.f);
            const float sid_post = PortApi::GetVarNs(c.ns.c_str(), L"state_id", -1.f);
            const bool  ran = (c.sid_pre != sid_post); // UpdateMergedSkeleton toggles it
            logger::write("CHAINPROF f=%u ns='%ls'  object_detected pre=%g mid=%g post=%g | "
                          "state_id pre=%g mid=%g post=%g | UpdateMergedSkeleton %s%s",
                g_frame_id, c.ns.c_str(),
                c.od_pre, c.od_mid, od_post,
                c.sid_pre, c.sid_mid, sid_post,
                ran ? "RAN" : "DID NOT RUN",
                (!ran && c.od_pre == 1.f)
                    ? "  <- gate saw object_detected=1 yet the chain did not run: fault is INSIDE [Present]"
                    : (!ran && c.od_pre == 0.f)
                    ? "  <- gate saw object_detected=0: the components' write did not survive to Present"
                    : "");
        }

        if (g_chaintrace_frames.load() > 0) {
            g_chain_trace.Vars("frame end (after [Present] post)");
            if (g_chaintrace_frames.fetch_sub(1) <= 1) {
                g_chain_trace.Close();
                logger::write("CHAINTRACE complete -> wwmi_dx12_chain_trace.log");
            }
        }

        if (present_cl) {
            PROF(PROF_ET_Submit);
            auto*               dev12 = (ID3D12Device*)sc->get_device()->get_native();
            auto*               q12 = (ID3D12CommandQueue*)queue->get_native();
            ID3D12CommandQueue* subq = q12;
            if (g_present_on_game_queue) {
                const void* gq = g_claim_exec_queue.load(std::memory_order_relaxed);
                if (gq) subq = reinterpret_cast<ID3D12CommandQueue*>(const_cast<void*>(gq));
            }
            {
                static int s_x18_last = -1;
                const int  now = (subq == q12) ? 0 : 1;
                if (now != s_x18_last) {
                    s_x18_last = now;
                    logger::write("X18: [Present] list now submitted on the %s queue %p",
                        now ? "GAME's draw" : "present", (void*)subq);
                }
            }
            const bool      pd_probe = MigotoPort::PresentDrawProbeArmed() && logger::enabled(1);
            ID3D12Resource* pd_bb = pd_probe ? bb12 : nullptr;
            {
                static int s_x34_last = -1;
                if ((int)g_present_flush_immediate_first != s_x34_last) {
                    s_x34_last = (int)g_present_flush_immediate_first;
                    logger::write("X34: ReShade's immediate command list is %s before a [Present] list that drew",
                        g_present_flush_immediate_first ? "FLUSHED" : "NOT flushed (old order)");
                }
            }
            const bool x34 = g_present_flush_immediate_first &&
                MigotoPort::OwnListDrawsIssued() != own_draws_before;
            if (x34) queue->flush_immediate_command_list();
            const bool on_game_queue = wwmi::tex_upload_policy::ShouldDrainDetachedOnEngineFrame(
                bind_back_buffer,
                g_frame_end_armed.load(std::memory_order_relaxed),
                g_game_submit_queue.load(std::memory_order_relaxed),
                reinterpret_cast<uint64_t>(subq));
            MigotoPort::FlushPendingUploads(present_cl, on_game_queue);
            IbHash::Record(present_cl); // the frame's one mesh hash rides this list: no second queue, no second signal
            // Leave the back buffer as ReShade's effects and next frame's game barriers expect it.
            MigotoPort::BackBufferRestore(present_cl, D3D12_RESOURCE_STATE_PRESENT);
            HotPath::GpuBracketEnd(present_cl, present_hp);
            g_gpu_timer.End(present_cl, present_gt);
            const HRESULT pd_close = pass.Submit(subq);
            if (on_game_queue) {
                if (SUCCEEDED(pd_close) && pass.Fence() && pass.LastSubmittedValue() > 0)
                    MigotoPort::CommitDetachedUploadsOnFence(present_cl, pass.Fence(), pass.LastSubmittedValue());
                else
                    MigotoPort::AbortRecordedDetachedUploads(present_cl);
            }
            if (pd_probe) {
                logger::write("PRESENTDRAW frame f=%u present_cl=%p close_hr=%08lX queue=%p (on_present queue %p) "
                              "bb=%p index=%u observed_state=0x%x swapchain=%p color_space=%u x34_flushed=%d",
                    g_frame_id, (void*)present_cl, (unsigned long)pd_close, (void*)subq, (void*)q12,
                    (void*)pd_bb, sc->get_current_back_buffer_index(),
                    pd_bb ? MigotoPort::QueryResourceState(pd_bb) : 0u, (void*)sc->get_native(),
                    (unsigned)sc->get_color_space(), (int)x34);
            }
            MigotoPort::PresentDrawProbeFrameDone();
            PortApi::SetFrameContext(dev12, nullptr, q12, (unsigned)rw, (unsigned)rh,
                DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN,
                nullptr, D3D12_RESOURCE_STATE_COMMON, nullptr);
            {
                static std::atomic<bool> once{ false };
                if (!once.exchange(true))
                    logger::write("PORT: [Present] now runs with a DX12 command list bound -- their `run =` "
                                  "compute chains can dispatch (%llu issued so far)",
                        MigotoPort::DispatchesIssued());
            }
        }
        {
            PROF(PROF_ET_Presence);
            PresenceTick(); // presence_tick.cpp
            PortApi::RunPendingPost();
        }
    }
}
