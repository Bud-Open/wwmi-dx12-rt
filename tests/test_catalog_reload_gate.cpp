// SPDX-License-Identifier: GPL-3.0-only
#include "catalog_reload_gate.hpp"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>
#include <vector>

int main()
{
    using namespace wwmi::catalog_reload;

    // 1. Single-threaded invariants.
    {
        Gate g;
        assert(!g.IsReloading());
        assert(g.ActiveReaders() == 0);
        {
            Gate::ReadGuard r1(g);
            assert(static_cast<bool>(r1));
            assert(g.ActiveReaders() == 1);
            {
                Gate::ReadGuard r2(g);
                assert(static_cast<bool>(r2));
                assert(g.ActiveReaders() == 2);
            }
            assert(g.ActiveReaders() == 1);
        }
        assert(g.ActiveReaders() == 0);

        g.BeginReload();
        assert(g.IsReloading());
        {
            Gate::ReadGuard denied(g);
            assert(!static_cast<bool>(denied));
            assert(g.ActiveReaders() == 0);
        }
        g.EndReload();
        assert(!g.IsReloading());
    }

    // 2. Scope hooks run in begin -> end order and restore GlobalGate on destruction.
    {
        static std::atomic<int> s_begin{ 0 };
        static std::atomic<int> s_end{ 0 };
        {
            CatalogReloadScope scope(
                +[]() noexcept { s_begin.fetch_add(1, std::memory_order_relaxed); },
                +[]() noexcept { s_end.fetch_add(1, std::memory_order_relaxed); });
            assert(!scope.Active());
            scope.Enter();
            assert(scope.Active());
            assert(GlobalGate().IsReloading());
            CatalogReadGuard denied;
            assert(!static_cast<bool>(denied));
            scope.Enter(); // idempotent
            assert(s_begin.load() == 1);
        }
        assert(s_begin.load() == 1);
        assert(s_end.load() == 1);
        assert(!GlobalGate().IsReloading());
        CatalogReadGuard allowed;
        assert(static_cast<bool>(allowed));
    }

    // 3. Multithreaded stress test: 6 reader threads + 1 writer performing 250 reload cycles.
    // Verifies strictly zero concurrent reader/writer overlap and zero data corruption.
    {
        Gate                  g;
        std::atomic<bool>     stop{ false };
        std::atomic<bool>     writer_mutating{ false };
        std::atomic<uint64_t> violations{ 0 };
        std::atomic<uint64_t> reader_reads{ 0 };
        std::atomic<uint64_t> reader_skips{ 0 };
        std::vector<uint32_t> shared_catalog(64, 1u);

        constexpr int kReaders = 6;
        std::vector<std::thread> readers;
        readers.reserve(kReaders);
        for (int t = 0; t < kReaders; ++t) {
            readers.emplace_back([&]() {
                while (!stop.load(std::memory_order_relaxed)) {
                    Gate::ReadGuard rg(g);
                    if (!rg) {
                        reader_skips.fetch_add(1, std::memory_order_relaxed);
                        std::this_thread::yield();
                        continue;
                    }
                    if (writer_mutating.load(std::memory_order_acquire)) {
                        violations.fetch_add(1, std::memory_order_relaxed);
                    }
                    const uint32_t first = shared_catalog.empty() ? 0u : shared_catalog[0];
                    for (uint32_t v : shared_catalog) {
                        if (v != first) {
                            violations.fetch_add(1, std::memory_order_relaxed);
                            break;
                        }
                    }
                    reader_reads.fetch_add(1, std::memory_order_relaxed);
                }
            });
        }

        for (uint32_t cycle = 2; cycle <= 251; ++cycle) {
            g.BeginReload();
            assert(g.ActiveReaders() == 0);
            writer_mutating.store(true, std::memory_order_release);
            shared_catalog.clear();
            shared_catalog.resize((cycle % 32) + 16, cycle);
            writer_mutating.store(false, std::memory_order_release);
            g.EndReload();
            if ((cycle & 7u) == 0) std::this_thread::yield();
        }

        stop.store(true, std::memory_order_release);
        for (auto& th : readers) th.join();

        assert(violations.load() == 0);
        assert(reader_reads.load() > 0);
        assert(g.ActiveReaders() == 0);
    }

    std::puts("test_catalog_reload_gate: OK");
    return 0;
}
