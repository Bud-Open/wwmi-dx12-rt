// SPDX-License-Identifier: GPL-3.0-only
#include "dxc_custom_shader.h"
#include "../../src/log.h"
#include <dxcapi.h>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace MigotoPort {

namespace {

template <class T>
struct ComPtr {
    T* p = nullptr;
    ComPtr() = default;
    ~ComPtr() { Reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    void Reset()
    {
        if (p) {
            p->Release();
            p = nullptr;
        }
    }
    T**      operator&() { Reset(); return &p; }
    T*       operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

class SimpleD3DBlob final : public ID3DBlob {
public:
    explicit SimpleD3DBlob(const void* data, size_t size)
        : data_(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size)
    {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(ID3D10Blob)) {
            *ppv = this;
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)rc_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const LONG n = rc_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n <= 0) {
            delete this;
            return 0;
        }
        return (ULONG)n;
    }
    LPVOID STDMETHODCALLTYPE GetBufferPointer() override { return data_.empty() ? nullptr : data_.data(); }
    SIZE_T STDMETHODCALLTYPE GetBufferSize() override { return data_.size(); }

private:
    std::atomic<LONG>    rc_{ 1 };
    std::vector<uint8_t> data_;
};

std::string WideToUtf8(const std::wstring& ws)
{
    if (ws.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, ws.data(), (int)ws.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), (int)ws.size(), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
    return out;
}

class DxcCustomIncludeHandler final : public IDxcIncludeHandler {
public:
    DxcCustomIncludeHandler(IDxcUtils* utils, IDxcIncludeHandler* fallback,
        std::wstring shader_dir, std::wstring migoto_dir, ID3DInclude* d3d_inc)
        : utils_(utils),
          fallback_(fallback),
          shader_dir_(std::move(shader_dir)),
          migoto_dir_(std::move(migoto_dir)),
          d3d_inc_(d3d_inc)
    {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDxcIncludeHandler)) {
            *ppv = this;
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)rc_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override { return (ULONG)rc_.fetch_sub(1, std::memory_order_acq_rel) - 1; }

    HRESULT STDMETHODCALLTYPE LoadSource(LPCWSTR pFilename, IDxcBlob** ppIncludeSource) override
    {
        if (!ppIncludeSource) return E_POINTER;
        *ppIncludeSource = nullptr;
        if (!pFilename || !pFilename[0] || !utils_) return E_INVALIDARG;

        const std::filesystem::path req(pFilename);
        std::vector<std::filesystem::path> candidates;
        if (req.is_absolute()) {
            candidates.push_back(req);
        } else {
            if (!shader_dir_.empty()) candidates.push_back(std::filesystem::path(shader_dir_) / req);
            if (!migoto_dir_.empty()) candidates.push_back(std::filesystem::path(migoto_dir_) / req);
            candidates.push_back(req);
        }
        for (const auto& c : candidates) {
            std::error_code ec;
            if (std::filesystem::is_regular_file(c, ec)) {
                ComPtr<IDxcBlobEncoding> enc;
                const HRESULT hr = utils_->LoadFile(c.c_str(), nullptr, &enc);
                if (SUCCEEDED(hr) && enc) {
                    *ppIncludeSource = enc.p;
                    enc.p->AddRef();
                    return S_OK;
                }
            }
        }
        if (d3d_inc_) {
            const std::string a = WideToUtf8(pFilename);
            LPCVOID           data = nullptr;
            UINT              bytes = 0;
            if (SUCCEEDED(d3d_inc_->Open(D3D_INCLUDE_LOCAL, a.c_str(), nullptr, &data, &bytes)) && data) {
                ComPtr<IDxcBlobEncoding> enc;
                const HRESULT            hr = utils_->CreateBlob(data, bytes, DXC_CP_UTF8, &enc);
                d3d_inc_->Close(data);
                if (SUCCEEDED(hr) && enc) {
                    *ppIncludeSource = enc.p;
                    enc.p->AddRef();
                    return S_OK;
                }
            }
        }
        if (fallback_) return fallback_->LoadSource(pFilename, ppIncludeSource);
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }

private:
    std::atomic<LONG>   rc_{ 1 };
    IDxcUtils*          utils_ = nullptr;
    IDxcIncludeHandler* fallback_ = nullptr;
    std::wstring        shader_dir_;
    std::wstring        migoto_dir_;
    ID3DInclude*        d3d_inc_ = nullptr;
};

std::mutex            g_dxc_mtx;
std::wstring          g_dxc_dir;
bool                  g_dxc_tried = false;
bool                  g_dxc_ok = false;
DxcCreateInstanceProc g_dxc_create = nullptr;
DxcCreateInstanceProc g_dxil_create = nullptr;

std::vector<std::wstring> CandidateDxcDirsLocked()
{
    std::vector<std::wstring> out;
    if (!g_dxc_dir.empty()) out.push_back(g_dxc_dir);

    HMODULE hm = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&CandidateDxcDirsLocked), &hm) && hm) {
        wchar_t path[MAX_PATH]{};
        const DWORD n = PortRealGetModuleFileNameW(hm, path, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            const std::filesystem::path dir = std::filesystem::path(path).parent_path();
            out.push_back((dir / L"wwmi_dx12" / L"dxc").wstring());
            out.push_back((dir / L"dxc").wstring());
            out.push_back(dir.wstring());
        }
    }
    return out;
}

bool EnsureDxcLoadedLocked()
{
    if (g_dxc_ok) return true;
    if (g_dxc_tried) return false;
    g_dxc_tried = true;

    for (const std::wstring& dir : CandidateDxcDirsLocked()) {
        const std::wstring dxc_path = dir + L"\\dxcompiler.dll";
        const std::wstring dxil_path = dir + L"\\dxil.dll";
        std::error_code    ec;
        if (!std::filesystem::is_regular_file(dxc_path, ec)) continue;

        // Load dxil.dll first so dxcompiler.dll finds the validator already loaded in-process.
        HMODULE h_dxil = std::filesystem::is_regular_file(dxil_path, ec)
            ? LoadLibraryExW(dxil_path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)
            : nullptr;
        HMODULE h_dxc = LoadLibraryExW(dxc_path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!h_dxc) {
            if (h_dxil) FreeLibrary(h_dxil);
            continue;
        }
        auto create_dxc = reinterpret_cast<DxcCreateInstanceProc>(GetProcAddress(h_dxc, "DxcCreateInstance"));
        if (!create_dxc) {
            FreeLibrary(h_dxc);
            if (h_dxil) FreeLibrary(h_dxil);
            continue;
        }
        g_dxc_create = create_dxc;
        g_dxil_create = h_dxil
            ? reinterpret_cast<DxcCreateInstanceProc>(GetProcAddress(h_dxil, "DxcCreateInstance"))
            : nullptr;
        g_dxc_ok = true;
        logger::event("PORT: DXC custom-shader backend loaded from %S (dxil=%s)",
            dir.c_str(), g_dxil_create ? "yes" : "no");
        return true;
    }
    logger::event("PORT: DXC custom-shader backend unavailable (dxcompiler.dll not found)");
    return false;
}

UINT32 DetectSourceCodePage(const void* src, size_t src_size)
{
    if (!src || src_size < 2) return DXC_CP_UTF8;
    const auto* b = static_cast<const uint8_t*>(src);
    if (b[0] == 0xFF && b[1] == 0xFE) return DXC_CP_UTF16;
    return DXC_CP_UTF8;
}

} // namespace

void SetCustomShaderDxcDir(const wchar_t* dir)
{
    std::lock_guard<std::mutex> l(g_dxc_mtx);
    const std::wstring next = dir ? dir : L"";
    if (next == g_dxc_dir) return;
    g_dxc_dir = next;
    if (!g_dxc_ok) g_dxc_tried = false;
}

bool IsRunningUnderWine()
{
    static const bool cached = []() {
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        return ntdll && GetProcAddress(ntdll, "wine_get_version") != nullptr;
    }();
    return cached;
}

bool IsCustomShaderDxcAvailable()
{
    std::lock_guard<std::mutex> l(g_dxc_mtx);
    return EnsureDxcLoadedLocked();
}

bool PreferDxcForCustomShaders()
{
    return SelectCustomShaderBackend(IsRunningUnderWine(), IsCustomShaderDxcAvailable()) ==
        CustomShaderBackend::DxcPrimary;
}

bool CompileCustomShaderWithDxc(
    const void* src,
    size_t src_size,
    const wchar_t* wpath,
    char stage_type,
    const D3D_SHADER_MACRO* macros,
    UINT compile_flags,
    ID3DInclude* include_handler,
    ID3DBlob** ppBytecode,
    std::string* error_out)
{
    if (ppBytecode) *ppBytecode = nullptr;
    if (error_out) error_out->clear();
    if (!src || !src_size || !ppBytecode) return false;

    DxcCreateInstanceProc create_dxc = nullptr;
    DxcCreateInstanceProc create_dxil = nullptr;
    {
        std::lock_guard<std::mutex> l(g_dxc_mtx);
        if (!EnsureDxcLoadedLocked()) return false;
        create_dxc = g_dxc_create;
        create_dxil = g_dxil_create;
    }

    ComPtr<IDxcUtils>     utils;
    ComPtr<IDxcCompiler3> compiler;
    if (FAILED(create_dxc(CLSID_DxcUtils, IID_PPV_ARGS(&utils))) || !utils ||
        FAILED(create_dxc(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler))) || !compiler) {
        if (error_out) *error_out = "DXC: failed to create IDxcUtils / IDxcCompiler3";
        return false;
    }

    std::wstring shader_dir;
    std::wstring shader_name = wpath ? std::wstring(wpath) : L"custom_shader.hlsl";
    if (wpath && wpath[0]) {
        shader_dir = std::filesystem::path(wpath).parent_path().wstring();
    }
    wchar_t migoto_buf[MAX_PATH]{};
    MigotoPort::MigotoDir(migoto_buf, MAX_PATH);
    std::wstring migoto_dir(migoto_buf);

    std::vector<std::pair<std::string, std::string>> macro_vec;
    if (macros) {
        for (const D3D_SHADER_MACRO* m = macros; m->Name != nullptr; ++m) {
            macro_vec.emplace_back(m->Name, m->Definition ? m->Definition : "");
        }
    }

    const std::vector<std::string> utf8_args = BuildDxcCompileArgs(
        stage_type, (uint32_t)compile_flags, macro_vec, WideToUtf8(shader_dir), WideToUtf8(migoto_dir));
    if (utf8_args.empty()) {
        if (error_out) *error_out = "DXC: unsupported shader stage";
        return false;
    }

    std::vector<std::wstring> wide_args;
    wide_args.reserve(utf8_args.size() + 1);
    wide_args.push_back(shader_name);
    for (const auto& a : utf8_args) wide_args.push_back(Utf8ToWide(a));

    std::vector<LPCWSTR> argv;
    argv.reserve(wide_args.size());
    for (const auto& w : wide_args) argv.push_back(w.c_str());

    ComPtr<IDxcIncludeHandler> default_inc;
    utils->CreateDefaultIncludeHandler(&default_inc);
    DxcCustomIncludeHandler inc_bridge(utils.p, default_inc.p, shader_dir, migoto_dir, include_handler);

    DxcBuffer src_buf{};
    src_buf.Ptr = src;
    src_buf.Size = src_size;
    src_buf.Encoding = DetectSourceCodePage(src, src_size);

    ComPtr<IDxcResult> result;
    const HRESULT      hr = compiler->Compile(&src_buf, argv.data(), (UINT32)argv.size(),
        &inc_bridge, IID_PPV_ARGS(&result));

    if (result) {
        ComPtr<IDxcBlobUtf8> errs;
        if (SUCCEEDED(result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errs), nullptr)) &&
            errs && errs->GetStringLength() > 0 && error_out) {
            error_out->assign(errs->GetStringPointer(), errs->GetStringLength());
        }
    }
    if (FAILED(hr) || !result) {
        if (error_out && error_out->empty()) *error_out = "DXC: IDxcCompiler3::Compile failed";
        return false;
    }

    HRESULT status = E_FAIL;
    if (FAILED(result->GetStatus(&status)) || FAILED(status)) return false;

    ComPtr<IDxcBlob> obj;
    if (FAILED(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&obj), nullptr)) || !obj ||
        !obj->GetBufferPointer() || obj->GetBufferSize() < 32) {
        if (error_out && error_out->empty()) *error_out = "DXC: compiled object blob missing";
        return false;
    }

    // Ensure DXIL container carries a valid validator signature if dxil.dll did not auto-sign.
    const void* out_ptr = obj->GetBufferPointer();
    size_t      out_sz  = obj->GetBufferSize();
    ComPtr<IDxcBlobEncoding> signed_blob;
    if (HasDxbcContainerZeroHash(out_ptr, out_sz) && create_dxil) {
        ComPtr<IDxcValidator> val;
        if (SUCCEEDED(create_dxil(CLSID_DxcValidator, IID_PPV_ARGS(&val))) && val &&
            SUCCEEDED(utils->CreateBlob(out_ptr, (UINT32)out_sz, 0, &signed_blob)) && signed_blob) {
            ComPtr<IDxcOperationResult> vres;
            HRESULT                     vhr = val->Validate(signed_blob.p, DxcValidatorFlags_InPlaceEdit, &vres);
            HRESULT                     vst = E_FAIL;
            if (SUCCEEDED(vhr) && vres && SUCCEEDED(vres->GetStatus(&vst)) && SUCCEEDED(vst)) {
                out_ptr = signed_blob->GetBufferPointer();
                out_sz = signed_blob->GetBufferSize();
            } else {
                if (error_out) {
                    ComPtr<IDxcBlobEncoding> verr;
                    if (vres && SUCCEEDED(vres->GetErrorBuffer(&verr)) && verr && verr->GetBufferSize())
                        error_out->assign((const char*)verr->GetBufferPointer(), verr->GetBufferSize());
                    else if (error_out->empty())
                        *error_out = "DXC: IDxcValidator failed to sign DXIL container";
                }
                return false;
            }
        }
    }

    *ppBytecode = new SimpleD3DBlob(out_ptr, out_sz);
    return true;
}

bool ReflectDxilShader(const void* data, size_t size, ID3D12ShaderReflection** out_refl)
{
    if (out_refl) *out_refl = nullptr;
    if (!data || size < 32 || !out_refl) return false;

    DxcCreateInstanceProc create_dxc = nullptr;
    {
        std::lock_guard<std::mutex> l(g_dxc_mtx);
        if (!EnsureDxcLoadedLocked()) return false;
        create_dxc = g_dxc_create;
    }

    ComPtr<IDxcUtils>               utils;
    ComPtr<IDxcContainerReflection> container;
    if (FAILED(create_dxc(CLSID_DxcUtils, IID_PPV_ARGS(&utils))) || !utils ||
        FAILED(create_dxc(CLSID_DxcContainerReflection, IID_PPV_ARGS(&container))) || !container) {
        return false;
    }

    ComPtr<IDxcBlobEncoding> blob;
    if (FAILED(utils->CreateBlobFromPinned(data, (UINT32)size, 0, &blob)) || !blob) return false;
    if (FAILED(container->Load(blob.p))) return false;

    UINT32 dxil_idx = 0;
    if (FAILED(container->FindFirstPartKind(DXC_PART_DXIL, &dxil_idx))) return false;

    const HRESULT hr = container->GetPartReflection(dxil_idx, IID_PPV_ARGS(out_refl));
    return SUCCEEDED(hr) && *out_refl != nullptr;
}

} // namespace MigotoPort
