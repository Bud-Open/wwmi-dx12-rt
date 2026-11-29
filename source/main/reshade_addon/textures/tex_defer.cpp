#include "tex_defer.h"
#include "../config.h"              // g_tex_deferred
#include "../mods/claim_state.h"    // g_geomods
#include "../migoto/dx12_pipeline.h"
#include "../../src/log.h"
#include <windows.h>
#include <d3d11.h>
#include <algorithm>
#include <iterator>
#include <string>

TexDeferWorker g_tex_defer;

namespace {
int ModOfNamespace(const std::wstring& ns)
{
    for (int md = 0; md < (int)g_geomods.size(); ++md)
        if (_wcsicmp(g_geomods[md].wcl_ns.c_str(), ns.c_str()) == 0) return md;
    return -1;
}
} // namespace

std::atomic<uint32_t>& TexDeferWorker::Slot(int mod)
{
    Table* t = table_.load(std::memory_order_relaxed);
    if (!t || mod >= t->n) {
        int n = t ? t->n : 64;
        while (n <= mod) n *= 2;
        auto grown = std::make_unique<Table>();
        grown->v = std::make_unique<std::atomic<uint32_t>[]>(n);
        grown->n = n;
        for (int i = 0; i < n; ++i)
            grown->v[i].store(t && i < t->n ? t->v[i].load(std::memory_order_relaxed) : 0, std::memory_order_relaxed);
        t = grown.get();
        tables_.push_back(std::move(grown));
        table_.store(t, std::memory_order_release);
    }
    return t->v[mod];
}

std::vector<std::wstring> NamespacesOnScreen()
{
    std::vector<std::wstring> namespaces;
    for (int md = 0; md < (int)g_geomods.size(); ++md) {
        if (!ModOnScreen(md) || g_tex_defer.Pending(md)) continue;
        const std::wstring& ns = g_geomods[md].wcl_ns;
        if (!ns.empty() && std::find(namespaces.begin(), namespaces.end(), ns) == namespaces.end())
            namespaces.push_back(ns);
    }
    return namespaces;
}

void TexDeferWorker::Start()
{
    PortApi::SetTextureDeferral(&TexDeferWorker::Offer, this);
}

bool TexDeferWorker::Offer(const PortApi::DeferredTexture& t, void* user)
{
    if (!g_tex_deferred) return false;
    TexDeferWorker* self = static_cast<TexDeferWorker*>(user);
    const unsigned  gen = PortApi::LoadGeneration();
    const int       mod = ModOfNamespace(PortApi::NamespaceOfResource(t.fq_name));
    {
        std::lock_guard l(self->mtx_);
        if (self->stop_) return false;
        if (gen != self->gen_.load(std::memory_order_relaxed)) {
            self->gen_.store(gen, std::memory_order_relaxed);
            if (Table* tb = self->table_.load(std::memory_order_relaxed))
                for (int i = 0; i < tb->n; ++i) tb->v[i].store(0, std::memory_order_relaxed);
            for (auto r = self->returns_.begin(); r != self->returns_.end();)
                r = r->second.gen != gen ? self->returns_.erase(r) : std::next(r);
        }
        // Counted here, on the drawing thread, so the draw that asked already sees its mod as loading.
        if (mod >= 0) self->Slot(mod).fetch_add(1, std::memory_order_acq_rel);
        self->in_flight_.fetch_add(1, std::memory_order_acq_rel);
        Job        job{ t, mod, gen };
        const auto back = self->returns_.find(t.fq_name);
        if (back != self->returns_.end()) {
            if (back->second.gen == gen) job.tex.maxsize = back->second.maxsize;
            self->returns_.erase(back);
        }
        self->queue_.push_back(std::move(job));
        if (!self->thread_.joinable()) self->thread_ = std::thread(&TexDeferWorker::Run, self);
    }
    self->cv_.notify_one();
    return true;
}

void TexDeferWorker::Run()
{
    for (;;) {
        std::deque<Job> batch;
        {
            std::unique_lock l(mtx_);
            cv_.wait(l, [this] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            batch.swap(queue_);
        }
        LARGE_INTEGER f;
        LARGE_INTEGER t0;
        LARGE_INTEGER t1;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
        unsigned made = 0;
        unsigned queued_gpu = 0;
        unsigned stale = 0;
        unsigned smaller = 0;
        LONGLONG locked = 0;
        LONGLONG longest = 0;
        for (const Job& job : batch) {
            {
                std::lock_guard l(mtx_);
                if (stop_) return;
            }
            bool deferred_to_publish = false;
            if (PortApi::LoadGeneration() != job.gen) {
                ++stale;
            } else {
                LARGE_INTEGER a;
                LARGE_INTEGER b;
                LARGE_INTEGER c;
                QueryPerformanceCounter(&a);
                ID3D11Resource* res = nullptr;
                {
                    MigotoPort::ScopedDetachedWorldUpload detached_scope;
                    res = PortApi::LoadDeferredTexture(job.tex);
                }
                QueryPerformanceCounter(&b);
                if (res) {
                    const auto st = MigotoPort::QueryUploadTicket(res);
                    if (wwmi::tex_upload_policy::IsTicketPendingGpu(st)) {
                        // Hold until the GameQueue upload fence completes; PublishReady() finishes publication
                        // and releases Slot(mod) + in_flight_.
                        bool stopped_now = false;
                        {
                            std::lock_guard l(mtx_);
                            if (stop_) {
                                stopped_now = true;
                            } else {
                                pending_publish_.push_back({ job.tex.fq_name, res, job.mod, job.gen });
                                has_pending_publish_.store(true, std::memory_order_release);
                                deferred_to_publish = true;
                                ++queued_gpu;
                                if (job.tex.maxsize) ++smaller;
                            }
                        }
                        if (stopped_now) {
                            MigotoPort::CancelPendingUploadFor(res);
                            MigotoPort::ConsumeUploadTicket(res);
                            res->Release();
                            return;
                        }
                    } else if (wwmi::tex_upload_policy::CanPublishDeferredTexture(
                                   job.gen, PortApi::LoadGeneration(), true, st)) {
                        MigotoPort::ConsumeUploadTicket(res);
                        if (PortApi::PublishDeferredTextureForGeneration(job.tex.fq_name.c_str(), res, job.gen)) {
                            ++made;
                            if (job.tex.maxsize) ++smaller;
                        } else {
                            res->Release();
                            PortApi::ClearDeferredTexturePending(job.tex.fq_name.c_str(), job.gen);
                        }
                    } else {
                        MigotoPort::CancelPendingUploadFor(res);
                        MigotoPort::ConsumeUploadTicket(res);
                        res->Release();
                        PortApi::ClearDeferredTexturePending(job.tex.fq_name.c_str(), job.gen);
                    }
                } else {
                    PortApi::ClearDeferredTexturePending(job.tex.fq_name.c_str(), job.gen);
                }
                QueryPerformanceCounter(&c);
                locked += c.QuadPart - b.QuadPart;
                if (b.QuadPart - a.QuadPart > longest) longest = b.QuadPart - a.QuadPart;
            }
            if (!deferred_to_publish) {
                std::lock_guard l(mtx_);
                if (job.mod >= 0 && job.gen == gen_.load(std::memory_order_relaxed))
                    Slot(job.mod).fetch_sub(1, std::memory_order_acq_rel);
                in_flight_.fetch_sub(1, std::memory_order_acq_rel);
            }
        }
        if (made) loaded_.fetch_add(made, std::memory_order_acq_rel);
        QueryPerformanceCounter(&t1);
        std::vector<std::wstring> namespaces;
        for (const Job& job : batch) {
            std::wstring ns = PortApi::NamespaceOfResource(job.tex.fq_name);
            if (std::find(namespaces.begin(), namespaces.end(), ns) == namespaces.end()) namespaces.push_back(std::move(ns));
        }
        const double ms = 1000.0 / (double)f.QuadPart;
        logger::write("TEXDEFER '%ls'%s: loaded %u (%u awaiting GPU) of %zu texture(s), %u of them asked for at the size they were let go at, "
                      "in %.0f ms, %.0f ms of it under the engine lock (longest texture %.0f ms)%s",
            namespaces.front().c_str(), namespaces.size() > 1 ? " and others" : "", made + queued_gpu, queued_gpu, batch.size(), smaller,
            (double)(t1.QuadPart - t0.QuadPart) * ms, (double)locked * ms, (double)longest * ms,
            stale ? " -- some were asked for before the inis were reloaded, not loaded" : "");
    }
}

bool TexDeferWorker::PublishReady()
{
    if (!has_pending_publish_.load(std::memory_order_acquire))
        return false;

    std::vector<PendingPublish> items;
    {
        std::lock_guard l(mtx_);
        if (pending_publish_.empty()) {
            has_pending_publish_.store(false, std::memory_order_release);
            return false;
        }
        items.swap(pending_publish_);
    }

    const unsigned cur_gen = PortApi::LoadGeneration();
    std::vector<PendingPublish> still_waiting;
    struct DoneCount {
        int      mod = -1;
        unsigned gen = 0;
        bool     made = false;
    };
    std::vector<DoneCount> done_counts;
    bool published_any = false;

    for (PendingPublish& item : items) {
        if (item.gen != cur_gen) {
            MigotoPort::CancelPendingUploadFor(item.res);
            MigotoPort::ConsumeUploadTicket(item.res);
            if (item.res) item.res->Release();
            PortApi::ClearDeferredTexturePending(item.fq_name.c_str(), item.gen);
            done_counts.push_back({ item.mod, item.gen, false });
            continue;
        }
        const auto st = MigotoPort::QueryUploadTicket(item.res);
        if (wwmi::tex_upload_policy::IsTicketPendingGpu(st)) {
            still_waiting.push_back(std::move(item));
            continue;
        }
        MigotoPort::ConsumeUploadTicket(item.res);
        bool made = false;
        if (wwmi::tex_upload_policy::CanPublishDeferredTexture(item.gen, cur_gen, true, st) &&
            PortApi::PublishDeferredTextureForGeneration(item.fq_name.c_str(), item.res, item.gen)) {
            made = true;
            published_any = true;
        } else {
            if (item.res) item.res->Release();
            PortApi::ClearDeferredTexturePending(item.fq_name.c_str(), item.gen);
        }
        done_counts.push_back({ item.mod, item.gen, made });
    }

    std::vector<PendingPublish> drop_on_stop;
    {
        std::lock_guard l(mtx_);
        if (stop_) {
            drop_on_stop.swap(still_waiting);
        } else if (!still_waiting.empty()) {
            pending_publish_.insert(pending_publish_.begin(),
                std::make_move_iterator(still_waiting.begin()),
                std::make_move_iterator(still_waiting.end()));
        }
        has_pending_publish_.store(!pending_publish_.empty(), std::memory_order_release);
        for (const DoneCount& d : done_counts) {
            if (d.mod >= 0 && d.gen == gen_.load(std::memory_order_relaxed))
                Slot(d.mod).fetch_sub(1, std::memory_order_acq_rel);
            in_flight_.fetch_sub(1, std::memory_order_acq_rel);
            if (d.made) loaded_.fetch_add(1, std::memory_order_acq_rel);
        }
    }

    for (PendingPublish& item : drop_on_stop) {
        MigotoPort::CancelPendingUploadFor(item.res);
        MigotoPort::ConsumeUploadTicket(item.res);
        if (item.res) item.res->Release();
    }
    return published_any;
}

void TexDeferWorker::ReturnAt(const std::wstring& fq_name, unsigned maxsize)
{
    std::lock_guard l(mtx_);
    returns_[fq_name] = { maxsize, PortApi::LoadGeneration() };
}

void TexDeferWorker::Stop()
{
    PortApi::SetTextureDeferral(nullptr, nullptr);
    {
        std::lock_guard l(mtx_);
        stop_ = true;
        queue_.clear();
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();

    std::vector<PendingPublish> leftover;
    {
        std::lock_guard l(mtx_);
        leftover.swap(pending_publish_);
        has_pending_publish_.store(false, std::memory_order_release);
        in_flight_.store(0, std::memory_order_release);
    }
    for (PendingPublish& item : leftover) {
        MigotoPort::CancelPendingUploadFor(item.res);
        MigotoPort::ConsumeUploadTicket(item.res);
        if (item.res) item.res->Release();
    }
}
