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
        // Count only admitted readers. ActiveReaders() also includes
        // attempts between increment and the second reloading check.
        // -1 reserves the test catalog for the writer, independently of Gate.
        std::atomic<int>      occupants{ 0 };
        std::atomic<int>      ready{ 0 };
        std::atomic<uint32_t> observed{ 0 };
        std::atomic<uint64_t> reader_reads{ 0 };
        std::atomic<uint64_t> reader_skips{ 0 };
        std::vector<uint32_t> shared_catalog(64, 1u);

        constexpr int kReaders = 6;
        std::vector<std::thread> readers;
        readers.reserve(kReaders);
        for (int t = 0; t < kReaders; ++t) {
            readers.emplace_back([&]() {
                bool initial = true;
                while (!stop.load(std::memory_order_relaxed)) {
                    Gate::ReadGuard rg(g);
                    if (!rg) {
                        reader_skips.fetch_add(1, std::memory_order_relaxed);
                        std::this_thread::yield();
                        continue;
                    }
                    const int prior = occupants.fetch_add(1);
                    assert(prior >= 0 && "reader entered during catalog mutation");
                    if (initial) {
                        initial = false;
                        ++ready;
                        // Hold all six guards until the writer closes the gate.
                        while (!g.IsReloading()) std::this_thread::yield();
                    }
                    assert(!shared_catalog.empty());
                    const uint32_t first = shared_catalog.front();
                    assert(shared_catalog.size() == (first == 1 ? 64u : first % 32 + 16));
                    for (uint32_t v : shared_catalog) assert(v == first);
                    observed.store(first, std::memory_order_relaxed);
                    --occupants;
                    reader_reads.fetch_add(1, std::memory_order_relaxed);
                }
            });
        }

        while (ready.load() != kReaders) std::this_thread::yield();
        for (uint32_t cycle = 2; cycle <= 251; ++cycle) {
            g.BeginReload();
            // This must fail rather than wait if BeginReload returned early.
            int expected = 0;
            const bool exclusive = occupants.compare_exchange_strong(expected, -1);
            assert(exclusive && "writer entered with admitted readers");
            if (cycle == 2) {
                while (!reader_skips.load()) std::this_thread::yield();
            }
            shared_catalog.clear();
            shared_catalog.resize((cycle % 32) + 16, cycle);
            occupants.store(0);
            g.EndReload();
            // Leave bursts of contended reloads, but require real readers
            // to validate a new snapshot at each checkpoint.
            if ((cycle & 7u) == 0 || cycle == 251) {
                while (observed.load(std::memory_order_relaxed) != cycle)
                    std::this_thread::yield();
            }
        }

        stop.store(true, std::memory_order_release);
        for (auto& th : readers) th.join();

        assert(occupants.load() == 0);
        assert(reader_reads.load() >= kReaders);
        assert(reader_skips.load() > 0);
        assert(shared_catalog == std::vector<uint32_t>(251 % 32 + 16, 251));
        assert(g.ActiveReaders() == 0);
    }

    std::puts("test_catalog_reload_gate: OK");
    return 0;
}
