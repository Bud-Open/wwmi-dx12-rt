// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <atomic>
#include <cstdint>
#include <thread>

namespace wwmi::catalog_reload {

enum class Trigger : int {
    None = 0,
    HotkeyF10 = 1,
    Overlay = 2,
};

inline const char* TriggerName(Trigger t) noexcept
{
    switch (t) {
    case Trigger::HotkeyF10: return "VK_F10";
    case Trigger::Overlay:   return "overlay";
    default:                 return "none";
    }
}

// Lock-free reader-side quiescence gate using seq_cst Dekker handshake.
// Readers pay only an acquire load + seq_cst RMW when not reloading and never block.
// Writers set reloading=true (seq_cst) and wait until active_readers drains to 0.
class Gate {
public:
    class ReadGuard {
    public:
        explicit ReadGuard(Gate& g) noexcept : gate_(&g)
        {
            if (gate_->reloading_.load(std::memory_order_acquire)) return;
            gate_->active_readers_.fetch_add(1, std::memory_order_seq_cst);
            if (gate_->reloading_.load(std::memory_order_seq_cst)) {
                gate_->active_readers_.fetch_sub(1, std::memory_order_release);
                return;
            }
            entered_ = true;
        }
        ~ReadGuard() noexcept
        {
            if (entered_) gate_->active_readers_.fetch_sub(1, std::memory_order_release);
        }
        ReadGuard(const ReadGuard&) = delete;
        ReadGuard& operator=(const ReadGuard&) = delete;
        explicit operator bool() const noexcept { return entered_; }

    private:
        Gate* gate_ = nullptr;
        bool  entered_ = false;
    };

    void BeginReload() noexcept
    {
        reloading_.store(true, std::memory_order_seq_cst);
        while (active_readers_.load(std::memory_order_seq_cst) != 0) {
            std::this_thread::yield();
        }
    }

    void EndReload() noexcept
    {
        reloading_.store(false, std::memory_order_release);
    }

    bool IsReloading() const noexcept
    {
        return reloading_.load(std::memory_order_acquire);
    }

    uint32_t ActiveReaders() const noexcept
    {
        return active_readers_.load(std::memory_order_acquire);
    }

private:
    std::atomic<bool>     reloading_{ false };
    std::atomic<uint32_t> active_readers_{ 0 };
};

inline Gate& GlobalGate() noexcept
{
    static Gate g;
    return g;
}

class CatalogReadGuard {
public:
    CatalogReadGuard() noexcept : guard_(GlobalGate()) {}
    explicit operator bool() const noexcept { return static_cast<bool>(guard_); }

private:
    Gate::ReadGuard guard_;
};

class CatalogReloadScope {
public:
    using HookFn = void (*)() noexcept;

    explicit CatalogReloadScope(HookFn on_begin = nullptr, HookFn on_end = nullptr) noexcept
        : on_begin_(on_begin), on_end_(on_end)
    {}
    ~CatalogReloadScope() noexcept { Leave(); }

    CatalogReloadScope(const CatalogReloadScope&) = delete;
    CatalogReloadScope& operator=(const CatalogReloadScope&) = delete;

    void Enter() noexcept
    {
        if (active_) return;
        GlobalGate().BeginReload();
        if (on_begin_) on_begin_();
        active_ = true;
    }

    void Leave() noexcept
    {
        if (!active_) return;
        if (on_end_) on_end_();
        GlobalGate().EndReload();
        active_ = false;
    }

    bool Active() const noexcept { return active_; }

private:
    HookFn on_begin_ = nullptr;
    HookFn on_end_ = nullptr;
    bool   active_ = false;
};

} // namespace wwmi::catalog_reload
