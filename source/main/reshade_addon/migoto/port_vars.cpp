// port_api: the engine's variables and custom resources, read and written by the addon.
#include "port_api_internal.h"
#include "globals.h"
#include "IniHandler.h"
#include "CommandList.h"
#include "dx12_wrap.h"
#include "rt_author_position_origin.hpp"
#include "dx12_pipeline.h"
#include "port_keygate.h"
#include <DDSTextureLoader.h>
#include "../../src/log.h"

#include <atomic>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace PortApi {

static std::unordered_map<const CustomResource*, unsigned> g_deferred_pending; // under the engine lock: -> the load it was deferred in
static std::atomic<bool (*)(const DeferredTexture&, void*)> g_defer_sink{ nullptr };
static std::atomic<void*>                                    g_defer_user{ nullptr };

void ForEachVariable(void (*cb)(const wchar_t* fq_name, float value, bool persist, void* user), void* user)
{
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || !cb) return;
    for (auto& kv : command_list_globals) {
        const CommandListVariable& v = kv.second;
        const bool                 persist = !!(v.flags & VariableFlags::PERSIST);
        cb(v.name.c_str(), v.fval, persist, user);
    }
}

void EngineValues::Take()
{
    locals.Take(); // captures every live registered local, including nested/namespaced lists
    vars.clear();
    vars.reserve(command_list_globals.size());
    for (const auto& kv : command_list_globals) vars.push_back(kv.second.fval);
    params = G->iniParams;
    shader_runs.clear();
    shader_runs.reserve(customShaders.size());
    for (const auto& kv : customShaders) shader_runs.emplace_back(kv.second.frame_no, kv.second.executions_this_frame);
}

void EngineValues::PutBack() const
{
    locals.PutBack(); // restore replay inputs/committed values without an additional local commit
    size_t i = 0;
    for (auto& kv : command_list_globals) {
        if (i == vars.size()) break;
        kv.second.fval = vars[i++];
    }
    G->iniParams = params;
    size_t s = 0;
    for (auto& kv : customShaders) {
        if (s == shader_runs.size()) break;
        kv.second.frame_no = shader_runs[s].first;
        kv.second.executions_this_frame = shader_runs[s++].second;
    }
}

static inline wchar_t FastTowlower(wchar_t c) noexcept
{
    if (c >= L'A' && c <= L'Z') return static_cast<wchar_t>(c + (L'a' - L'A'));
    if (static_cast<unsigned int>(c) < 0x80u) return c;
    return static_cast<wchar_t>(towlower(c));
}

static inline bool HasBufExt(const std::wstring& fn) noexcept
{
    if (fn.size() < 4) return false;
    const wchar_t* p = fn.data() + (fn.size() - 4);
    return p[0] == L'.' && FastTowlower(p[1]) == L'b' && FastTowlower(p[2]) == L'u' && FastTowlower(p[3]) == L'f';
}

static std::wstring VarKey(const wchar_t* fq_name)
{
    std::wstring k = fq_name;
    for (auto& ch : k) {
        if (ch == L'/') ch = L'\\';
        ch = FastTowlower(ch);
    }
    if (!k.empty() && k[0] == L'$') return k;
    if (!k.empty() && k[0] != L'\\') k.insert(k.begin(), L'\\');
    return L"$" + k;
}

// ns + name -> their fully-qualified key. The separator lives here, once, instead of at 15 call sites.
static std::wstring JoinNs(const wchar_t* ns, const wchar_t* name)
{
    std::wstring s = ns ? ns : L"";
    if (!s.empty() && s.back() != L'\\') s += L'\\';
    return s + (name ? name : L"");
}

float GetVarNs(const wchar_t* ns, const wchar_t* name, float def)
{
    return GetVar(JoinNs(ns, name).c_str(), def);
}

bool SetVarNs(const wchar_t* ns, const wchar_t* name, float value)
{
    return SetVar(JoinNs(ns, name).c_str(), value);
}

float GetVar(const wchar_t* fq_name, float def)
{
    if (!g_loaded || !fq_name) return def;
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    auto                                  it = command_list_globals.find(VarKey(fq_name));
    return (it == command_list_globals.end()) ? def : it->second.fval;
}

bool SetVar(const wchar_t* fq_name, float value)
{
    if (!g_loaded || !fq_name) return false;
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    auto                                  it = command_list_globals.find(VarKey(fq_name));
    if (it == command_list_globals.end()) return false;
    if (memcmp(&it->second.fval, &value, sizeof value) != 0 && MigotoPort::SelectionVarWatched(&it->second.fval))
        MigotoPort::BumpSelectionInputs();
    it->second.fval = value;
    return true;
}

float* VarSlotNs(const wchar_t* ns, const wchar_t* name)
{
    if (!g_loaded) return nullptr;
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    auto                                  it = command_list_globals.find(VarKey(JoinNs(ns, name).c_str()));
    return it == command_list_globals.end() ? nullptr : &it->second.fval;
}

void SetVarSlot(float* slot, float value)
{
    if (!g_loaded || !slot) return;
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (memcmp(slot, &value, sizeof value) != 0 && MigotoPort::SelectionVarWatched(slot))
        MigotoPort::BumpSelectionInputs();
    *slot = value;
}

bool VarSlotHolds(const float* slot, unsigned gen, float value)
{
    if (!slot || gen != g_generation.load(std::memory_order_acquire)) return false;
    const float held = *static_cast<const volatile float*>(slot);
    return gen == g_generation.load(std::memory_order_acquire) && memcmp(&held, &value, sizeof value) == 0;
}

ID3D12Resource* FindCustomResource(const wchar_t* fq_name)
{
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || !fq_name) return nullptr;
    auto it = customResources.find(fq_name);
    if (it == customResources.end()) return nullptr;

    DeferTexture(&it->second);
    it->second.Substantiate(g_dev.GetPassThroughOrigDevice1(),
        (D3D11_BIND_FLAG)0, (D3D11_RESOURCE_MISC_FLAG)0);
    if (MigotoPort::IsDetachedUploadNotReady(it->second.resource)) return nullptr;
    MigotoPort::WrapResource* wr = MigotoPort::AsWrapResource(it->second.resource);
    return wr ? wr->dx12 : nullptr;
}

ID3D12Resource* CustomResourceDx12(const void* custom)
{
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || !custom) return nullptr;
    CustomResource* r = const_cast<CustomResource*>(static_cast<const CustomResource*>(custom));
    r->Substantiate(g_dev.GetPassThroughOrigDevice1(), (D3D11_BIND_FLAG)0, (D3D11_RESOURCE_MISC_FLAG)0);
    if (MigotoPort::IsDetachedUploadNotReady(r->resource)) return nullptr;
    MigotoPort::WrapResource* wr = MigotoPort::AsWrapResource(r->resource);
    return wr ? wr->dx12 : nullptr;
}

static bool ReadCustomBufferLocked(CustomResource& cr, BufferResourceInfo* out)
{
    if (!cr.substantiated) {
        const CustomResourceType t = cr.override_type;
        const bool               declared_buffer = (t == CustomResourceType::BUFFER ||
            t == CustomResourceType::STRUCTURED_BUFFER ||
            t == CustomResourceType::RAW_BUFFER);
        const bool               buf_file = !declared_buffer && HasBufExt(cr.filename);

        if (!declared_buffer && !buf_file) return false;

        cr.Substantiate(g_dev.GetPassThroughOrigDevice1(),
            (D3D11_BIND_FLAG)0, (D3D11_RESOURCE_MISC_FLAG)0);
    }

    MigotoPort::WrapResource* wr = MigotoPort::AsWrapResource(cr.resource);
    if (!wr || !wr->dx12) return false;
    if (wr->dim != D3D11_RESOURCE_DIMENSION_BUFFER) return false; // textures go through the SRV walk

    out->dx12 = wr->dx12;
    out->gpu_va = (unsigned long long)wr->dx12->GetGPUVirtualAddress() + wr->gpu_va;

    if (auto* wb = static_cast<MigotoPort::WrapBuffer*>(wr)) {
        out->byte_width = wb->desc.ByteWidth;
        out->stride = wb->desc.StructureByteStride;
    }
    if (cr.stride) out->stride = cr.stride;
    if (!out->byte_width && cr.buf_size) out->byte_width = cr.buf_size;
    return true;
}

const void* FindCustomResourceHandle(const wchar_t* fq_name)
{
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || !fq_name) return nullptr;
    thread_local std::wstring lookup_key;
    lookup_key.assign(fq_name);
    auto it = customResources.find(lookup_key);
    return (it == customResources.end()) ? nullptr : static_cast<const void*>(&it->second);
}

bool ReadBufferResourceHandle(const void* handle, BufferResourceInfo* out)
{
    if (!out) return false;
    *out = BufferResourceInfo{};
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || !handle) return false;
    return ReadCustomBufferLocked(*const_cast<CustomResource*>(static_cast<const CustomResource*>(handle)), out);
}

bool GetBufferResource(const wchar_t* fq_name, BufferResourceInfo* out)
{
    if (!out) return false;
    *out = BufferResourceInfo{};

    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || !fq_name) return false;
    thread_local std::wstring lookup_key;
    lookup_key.assign(fq_name);
    auto it = customResources.find(lookup_key);
    if (it == customResources.end()) return false;
    return ReadCustomBufferLocked(it->second, out);
}

size_t BufferInitialData(const wchar_t* fq_name, void* out, size_t cap)
{
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || !fq_name || !out) return 0;
    auto it = customResources.find(fq_name);
    if (it == customResources.end() || !it->second.initial_data) return 0;
    const size_t n = (std::min)(cap, it->second.initial_data_size);
    memcpy(out, it->second.initial_data, n);
    return n;
}

bool UploadBufferResource(const wchar_t* fq_name, const void* data, size_t bytes)
{
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || !fq_name || !data || !bytes) return false;
    auto it = customResources.find(fq_name);
    if (it == customResources.end()) return false;
    MigotoPort::WrapResource* wr = MigotoPort::AsWrapResource(it->second.resource);
    if (!wr || !wr->dx12 || wr->dim != D3D11_RESOURCE_DIMENSION_BUFFER) return false;
    D3D12_HEAP_PROPERTIES hp{};
    D3D12_HEAP_FLAGS      hf{};
    if (SUCCEEDED(wr->dx12->GetHeapProperties(&hp, &hf)) && hp.Type == D3D12_HEAP_TYPE_UPLOAD) {
        void*             p = nullptr;
        const D3D12_RANGE none{ 0, 0 };
        if (FAILED(wr->dx12->Map(0, &none, &p)) || !p) return false;
        wwmi::author_position_origin::forget(wr->dx12);
        memcpy(p, data, bytes);
        const D3D12_RANGE wrote{ 0, bytes };
        wr->dx12->Unmap(0, &wrote);
        return true;
    }
    wwmi::author_position_origin::forget(wr->dx12);
    MigotoPort::QueueUpload(it->second.resource, data, bytes);
    return true;
}

void* AcquireBufferObject(const wchar_t* fq_name)
{
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    BufferResourceInfo                    bi;
    if (!GetBufferResource(fq_name, &bi)) return nullptr; // substantiates only a buffer, as above
    auto it = customResources.find(fq_name);
    if (it == customResources.end() || !it->second.resource) return nullptr;
    it->second.resource->AddRef();
    return it->second.resource;
}

void SetTextureDeferral(bool (*sink)(const DeferredTexture& t, void* user), void* user)
{
    if (sink) g_defer_user.store(user, std::memory_order_release);
    g_defer_sink.store(sink, std::memory_order_release);
}

void DeferTexture(CustomResource* r)
{
    const auto sink = g_defer_sink.load(std::memory_order_acquire);
    if (!sink || !r || r->substantiated || r->resource || r->view) return;
    const std::wstring& fn = r->filename;
    if (fn.size() < 4 || _wcsicmp(fn.c_str() + fn.size() - 4, L".dds") != 0) return;
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || r->substantiated || r->resource || r->view) return;
    const auto& names = CustomResourceNameIndex();
    const auto  n = names.find(r);
    if (n == names.end()) return;
    D3D11_BIND_FLAG bind = (D3D11_BIND_FLAG)(r->bind_flags | D3D11_BIND_SHADER_RESOURCE); // the flag its assignment would add
    if (r->override_bind_flags != CustomResourceBindFlags::INVALID) bind = (D3D11_BIND_FLAG)r->override_bind_flags;
    D3D11_RESOURCE_MISC_FLAG misc = r->misc_flags;
    if (r->override_misc_flags != ResourceMiscFlags::INVALID) misc = (D3D11_RESOURCE_MISC_FLAG)r->override_misc_flags;
    if (!sink({ n->second, fn, (unsigned)bind, (unsigned)misc, r->override_color_space == CustomColorSpace::SRGB },
            g_defer_user.load(std::memory_order_acquire)))
        return;
    r->substantiated = true; // Substantiate's first act, so the draw loads nothing itself
    r->bind_flags = bind;
    r->misc_flags = misc;
    g_deferred_pending[r] = g_generation;
}

bool DeferredPending(CustomResource* r)
{
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    return r && g_deferred_pending.count(r) != 0;
}

void LoadDeferredNow(CustomResource* r)
{
    if (!r || r->resource || r->view) return;
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    auto                                  it = g_deferred_pending.find(r);
    if (it == g_deferred_pending.end()) return;
    const bool this_load = it->second == g_generation;
    g_deferred_pending.erase(it);
    if (!g_loaded || !this_load || r->resource || r->view) return;
    ID3D11Resource* res = LoadDeferredTexture({ std::wstring(), r->filename, (unsigned)r->bind_flags, (unsigned)r->misc_flags,
        r->override_color_space == CustomColorSpace::SRGB });
    if (!res) return;
    r->resource = res;
    r->device = g_dev.GetPassThroughOrigDevice1();
    r->is_null = false;
    BumpPublishedTextureEpoch();
    MigotoPort::BumpSelectionInputs();
    const auto& names = CustomResourceNameIndex();
    const auto  n = names.find(r);
    logger::write("TEXDEFER-NOW %ls: a copy or a compute bind read it before the background load had -- loaded now, as on DX11",
        n != names.end() ? n->second.c_str() : r->filename.c_str());
}

ID3D11Resource* LoadDeferredTexture(const DeferredTexture& t)
{
    EnsureCOM();
    ID3D11Resource* res = nullptr;
    HRESULT         hr = DirectX::CreateDDSTextureFromFileEx(g_dev.GetPassThroughOrigDevice1(), t.filename.c_str(), t.maxsize,
        D3D11_USAGE_DEFAULT, t.bind_flags, 0, t.misc_flags, t.force_srgb,
        &res, nullptr, nullptr);
    if (FAILED(hr) && t.maxsize) {
        logger::write("PORT: %ls did not load at %u px or less (0x%08x) -- loaded in full", t.filename.c_str(), t.maxsize, (unsigned)hr);
        hr = DirectX::CreateDDSTextureFromFileEx(g_dev.GetPassThroughOrigDevice1(), t.filename.c_str(), 0,
            D3D11_USAGE_DEFAULT, t.bind_flags, 0, t.misc_flags, t.force_srgb,
            &res, nullptr, nullptr);
    }
    if (FAILED(hr)) logger::event("PORT: failed to load custom texture resource [%ls] %ls: 0x%08x",
        t.fq_name.c_str(), t.filename.c_str(), (unsigned)hr);
    return SUCCEEDED(hr) ? res : nullptr;
}

bool PublishDeferredTextureForGeneration(const wchar_t* fq_name, ID3D11Resource* res, unsigned expected_gen)
{
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || !fq_name || !res || g_generation.load(std::memory_order_acquire) != expected_gen) return false;
    auto it = customResources.find(fq_name);
    if (it == customResources.end() || it->second.resource || it->second.view) return false;
    CustomResource& r = it->second;
    r.resource = res;
    r.device = g_dev.GetPassThroughOrigDevice1();
    r.is_null = false; // LoadFromFile's outcome
    g_deferred_pending.erase(&r);
    BumpPublishedTextureEpoch();
    MigotoPort::BumpSelectionInputs();
    return true;
}

bool PublishDeferredTexture(const wchar_t* fq_name, ID3D11Resource* res)
{
    return PublishDeferredTextureForGeneration(fq_name, res, LoadGeneration());
}

void ClearDeferredTexturePending(const wchar_t* fq_name, unsigned expected_gen)
{
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || !fq_name || g_generation.load(std::memory_order_acquire) != expected_gen) return;
    auto it = customResources.find(fq_name);
    if (it == customResources.end()) return;
    g_deferred_pending.erase(&it->second);
}

// This ini load's .dds [Resource]s, under the engine lock.
static const std::vector<std::pair<const std::wstring*, CustomResource*>>& DdsResources()
{
    static std::vector<std::pair<const std::wstring*, CustomResource*>> s_list;
    static unsigned                                                     s_gen = ~0u;
    if (s_gen != g_generation) {
        s_gen = g_generation;
        s_list.clear();
        for (auto& kv : customResources) {
            const std::wstring& fn = kv.second.filename;
            if (fn.size() >= 4 && _wcsicmp(fn.c_str() + fn.size() - 4, L".dds") == 0 && _wcsnicmp(kv.first.c_str(), L"resource\\", 9) == 0)
                s_list.push_back({ &kv.first, &kv.second });
        }
    }
    return s_list;
}

static void LoadedTexturesWithPrefix(const std::wstring& prefix, std::vector<LoadedTexture>& out)
{
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded) return;
    for (const auto& [fq, rp] : DdsResources()) {
        CustomResource& r = *rp;
        if (!r.resource || _wcsnicmp(fq->c_str(), prefix.c_str(), prefix.size()) != 0) continue;
        MigotoPort::WrapResource* wr = MigotoPort::AsWrapResource(r.resource);
        if (!wr || !wr->dx12 || wr->dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D) continue;
        r.resource->AddRef();
        out.push_back({ { *fq, r.filename, (unsigned)r.bind_flags, (unsigned)r.misc_flags,
                            r.override_color_space == CustomColorSpace::SRGB },
            r.resource, wr->dx12 });
    }
}

void LoadedTexturesOf(const wchar_t* ns, std::vector<LoadedTexture>& out)
{
    if (!ns || !*ns) return;
    LoadedTexturesWithPrefix(std::wstring(L"resource\\") + ns + L"\\", out);
}

void LoadedTexturesAll(std::vector<LoadedTexture>& out)
{
    LoadedTexturesWithPrefix(L"resource\\", out);
}

ID3D11Resource* CreateEmptyTexture(const DeferredTexture& like, unsigned width, unsigned height, DXGI_FORMAT format)
{
    D3D11_TEXTURE2D_DESC d{};
    d.Width = width;
    d.Height = height;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = format;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = like.bind_flags | D3D11_BIND_SHADER_RESOURCE;
    d.MiscFlags = like.misc_flags & ~(D3D11_RESOURCE_MISC_TEXTURECUBE | D3D11_RESOURCE_MISC_GENERATE_MIPS);
    ID3D11Texture2D* tex = nullptr;
    const HRESULT    hr = g_dev.GetPassThroughOrigDevice1()->CreateTexture2D(&d, nullptr, &tex);
    if (FAILED(hr)) {
        logger::write("PORT: no %ux%u texture for a smaller copy of %ls: 0x%08x", width, height, like.filename.c_str(), (unsigned)hr);
        return nullptr;
    }
    return tex;
}

bool SwapTextureResource(const wchar_t* fq_name, ID3D11Resource* was, ID3D11Resource* fresh)
{
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || !fq_name || !was || !fresh) return false;
    auto it = customResources.find(fq_name);
    if (it == customResources.end() || it->second.resource != was) return false;
    CustomResource& r = it->second;
    r.resource = fresh;
    was->Release();
    if (r.view) {
        r.view->Release();
        r.view = nullptr;
    }
    r.is_null = false;
    BumpPublishedTextureEpoch();
    MigotoPort::BumpSelectionInputs();
    return true;
}

// This ini load's resource copies, unwrapped and out of the optimiser's batches, under the engine lock.
static const std::vector<ResourceCopyOperation*>& ResourceCopies()
{
    static std::vector<ResourceCopyOperation*> s_ops;
    static unsigned                            s_gen = ~0u;
    if (s_gen != g_generation) {
        s_gen = g_generation;
        s_ops.clear();
        for (CommandList* cl : registered_command_lists)
            for (const auto& c : cl->commands) {
                CommandListCommand* cmd = MigotoPort::UnwrapObserved(c.get());
                if (auto* op = dynamic_cast<ResourceCopyOperation*>(cmd))
                    s_ops.push_back(op);
                else if (auto* batch = dynamic_cast<ShaderResourceBatch*>(cmd))
                    for (const auto& o : batch->operations) s_ops.push_back(o.get());
            }
    }
    return s_ops;
}

void ReleaseOldTextures(const std::unordered_map<ID3D11Resource*, ID3D11Resource*>& old_to_new)
{
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || old_to_new.empty()) return;
    for (auto& kv : customResources) {
        CustomResource& r = kv.second;
        const auto      it = r.resource ? old_to_new.find(r.resource) : old_to_new.end();
        if (it == old_to_new.end() || !it->second) continue;
        it->second->AddRef();
        r.resource->Release();
        r.resource = it->second;
        if (r.view) {
            r.view->Release();
            r.view = nullptr;
        }
    }
    for (ResourceCopyOperation* op : ResourceCopies()) {
        if (!op->cached_view) continue;
        ID3D11Resource* res = nullptr;
        op->cached_view->GetResource(&res);
        if (!res) continue;
        const bool old = old_to_new.count(res) != 0;
        res->Release();
        if (!old) continue;
        op->cached_view->Release();
        op->cached_view = nullptr;
    }
}

std::unordered_set<ID3D11Resource*> HeldByRef(const std::vector<std::pair<std::wstring, ID3D11Resource*>>& textures)
{
    std::unordered_set<ID3D11Resource*> held;
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || textures.empty()) return held;
    std::unordered_map<ID3D11Resource*, const CustomResource*> own_of;
    for (const auto& [fq, res] : textures) {
        const auto it = customResources.find(fq);
        if (it != customResources.end()) own_of[res] = &it->second;
    }
    for (const auto& kv : customResources) {
        const auto it = kv.second.resource ? own_of.find(kv.second.resource) : own_of.end();
        if (it != own_of.end() && it->second != &kv.second) held.insert(it->first);
    }
    return held;
}

bool EvictTexture(const wchar_t* fq_name, ID3D11Resource* was)
{
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || !fq_name || !was) return false;
    auto it = customResources.find(fq_name);
    if (it == customResources.end() || it->second.resource != was) return false;
    CustomResource& r = it->second;
    r.resource = nullptr;
    was->Release();
    if (r.view) {
        r.view->Release();
        r.view = nullptr;
    }
    r.is_null = true;
    r.substantiated = false;
    g_deferred_pending.erase(&r);
    BumpPublishedTextureEpoch();
    MigotoPort::BumpSelectionInputs();
    return true;
}

void ForEachCustomResource(void (*cb)(const wchar_t*, const wchar_t*, int, bool, ID3D12Resource*, void*),
    void* user, bool (*want)(ID3D12Resource*, void*))
{
    if (!g_loaded || !cb) return;
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    for (auto& kv : customResources) {
        if (MigotoPort::IsDetachedUploadNotReady(kv.second.resource)) continue;
        MigotoPort::WrapResource* wr = MigotoPort::AsWrapResource(kv.second.resource);
        ID3D12Resource*           dx12 = wr ? wr->dx12 : nullptr;
        if (want && !want(dx12, user)) continue;
        cb(kv.first.c_str(), kv.second.filename.c_str(), (int)kv.second.override_type,
            kv.second.substantiated, dx12, user);
    }
}

bool AliasEmptyBufferResource(const wchar_t* dst_fq, const wchar_t* src_fq)
{
    std::lock_guard<std::recursive_mutex> engine_lk(EngineLock());
    if (!g_loaded || !dst_fq || !src_fq || !*dst_fq || !*src_fq) return false;
    auto lower_copy = [](const wchar_t* s) {
        std::wstring out(s);
        for (wchar_t& ch : out) ch = (wchar_t)towlower(ch);
        return out;
    };
    const std::wstring dst_key = lower_copy(dst_fq);
    const std::wstring src_key = lower_copy(src_fq);
    if (dst_key == src_key) return false;

    auto dit = customResources.find(dst_key);
    auto sit = customResources.find(src_key);
    if (dit == customResources.end() || sit == customResources.end()) return false;

    CustomResource& dst = dit->second;
    if (!dst.filename.empty() || dst.initial_data || dst.override_byte_width != -1 || dst.override_array != -1 ||
        dst.resource || dst.view)
        return false;
    const bool empty_buf_type = (dst.override_type == CustomResourceType::INVALID ||
        dst.override_type == CustomResourceType::BUFFER ||
        dst.override_type == CustomResourceType::STRUCTURED_BUFFER ||
        dst.override_type == CustomResourceType::RAW_BUFFER);
    if (!empty_buf_type)
        return false;

    BufferResourceInfo src_info{};
    if (!GetBufferResource(src_key.c_str(), &src_info) || !src_info.dx12 || !src_info.byte_width)
        return false;
    CustomResource& src = sit->second;
    if (!src.resource) return false;
    const UINT src_stride = src.stride ? src.stride : src_info.stride;
    if (dst.override_stride != -1 && src_stride && (UINT)dst.override_stride != src_stride)
        return false;

    dst.stride = src_stride;
    dst.offset = src.offset;
    dst.format = (src.format != DXGI_FORMAT_UNKNOWN)
        ? src.format
        : ((src.override_format != (DXGI_FORMAT)-1) ? src.override_format : DXGI_FORMAT_UNKNOWN);
    dst.buf_size = src.buf_size ? src.buf_size : src_info.byte_width;
    dst.is_null = false;
    dst.substantiated = true;
    dst.device = src.device ? src.device : g_dev.GetPassThroughOrigDevice1();
    dst.resource = src.resource;
    dst.resource->AddRef();
    return true;
}
} // namespace PortApi
