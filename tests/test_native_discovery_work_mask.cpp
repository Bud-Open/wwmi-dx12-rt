#include "../source/client/native_discovery.hpp"
#include "../source/client/rt_pack.hpp"
#include "../source/include/rt_mod_registration.hpp"
#include "../source/client/native_profile_archive.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

// Minimal deterministic CRC32C implementation for host-side unit tests.
extern "C" std::uint32_t crc32c_append(std::uint32_t crc, const unsigned char* data, std::size_t len)
{
    std::uint32_t c = ~crc;
    for (std::size_t i = 0; i < len; ++i) {
        c ^= data[i];
        for (int b = 0; b < 8; ++b)
            c = (c >> 1) ^ (0x82F63B78u & (0u - (c & 1u)));
    }
    return ~c;
}

using namespace hsin_rt;

static std::vector<NativeMeshIntent> filter_discovery_intents(const std::vector<NativeMeshIntent>& all)
{
    std::vector<NativeMeshIntent> out;
    for (const auto& i : all)
        if (i.wants_discovery()) out.push_back(i);
    return out;
}

static NativeProfile make_profile(unsigned guid, unsigned hash, unsigned verts)
{
    NativeProfile p{};
    p.object_guid = guid;
    p.content_hash = hash;
    p.vertices = verts;
    p.components.push_back(NativeComponent{ 0, 0, verts, 0, verts * 3u });
    return p;
}

static void test_settled_rest_proof_unpins_before_work_without_reprobe_loop()
{
    auto registry = std::make_shared<NativeProfileRegistry>();
    const std::vector<unsigned char> mod_bytes(120, 0x5Au);
    const std::uint32_t mod_hash = native_mesh_content_hash(mod_bytes);
    assert(registry->publish(make_profile(1001, mod_hash, 10)).inserted);

    NativeDiscovery disc(registry);
    NativeMeshIntent resolved_intent{};
    resolved_intent.object_guid = 1001;
    resolved_intent.content_hash = mod_hash;
    resolved_intent.enabled = true;
    resolved_intent.components.push_back(NativeIndexWindow{ 0, 0, 30 });
    disc.set_intents({ resolved_intent });
    assert(!disc.interested());
    assert(!disc.has_active_before_work());

    // Simulate a non-mod mesh whose (first, count) window accidentally matches the
    // known profile, triggering request_known_rest().
    NativeDiscovery::Writer fact{};
    fact.recording = Recording{ 0x100, 1, 1 };
    fact.rest = NativeRange{ ResourceKey{ 0x2000, 1 }, 0, 120, 0x80000 };
    fact.output = NativeRange{ ResourceKey{ 0x3000, 1 }, 0, 120, 0x90000 };
    fact.first = 0;
    fact.count = 10;

    const std::uint64_t cands[] = { 120 };
    // First call creates a new GPU rest_consumer request and activates BEFORE work.
    assert(disc.request_known_rest(fact, 0, cands));
    assert(disc.has_active_before_work());

    auto reqs = disc.requests(fact.recording, NativeDiscovery::ReadPoint::rest_consumer);
    assert(reqs.size() == 1);
    const std::uint64_t req_id = reqs[0]->id;

    // Duplicate call while in-flight deduplicates and returns false (must not re-arm).
    assert(!disc.request_known_rest(fact, 0, cands));

    // Forward, submit, signal, and complete with non-matching bytes (negative proof).
    disc.skin_forwarded(fact.recording, true);
    disc.submitted(fact.recording, 0xAAA, 1);
    disc.signalled(req_id, 0xAAA, 0xBBB, 1);
    assert(disc.has_active_before_work()); // still waiting GPU completion

    std::vector<unsigned char> non_mod_bytes(120, 0x33u);
    assert(disc.completed(req_id, 0xBBB, 1, non_mod_bytes));

    // publish() clears forwarded writers when !interested(), retains settled GPU rest proof.
    disc.publish();
    const auto bindings = disc.content_bindings();
    assert(bindings.empty()); // non-mod bytes didn't match any profile

    // Retained proof keeps pending_counts().bytes == 1 for dedup, yet BEFORE work is idle!
    assert(disc.pending_counts().bytes == 1);
    assert(disc.pending_counts().writers == 0);
    assert(!disc.has_active_before_work());

    // Next skin dispatch on the same non-mod rest buffer hits dedup -> returns false,
    // no duplicate GPU probe, and BEFORE work stays idle.
    NativeDiscovery::Writer next_fact = fact;
    next_fact.recording = Recording{ 0x100, 1, 2 };
    assert(!disc.request_known_rest(next_fact, 0, cands));
    assert(disc.requests(next_fact.recording, NativeDiscovery::ReadPoint::rest_consumer).empty());
    assert(!disc.has_active_before_work());

    // Overwriting the rest buffer invalidates the retained proof so a subsequent skin
    // dispatch CAN re-probe it and re-arm BEFORE work.
    assert(disc.written(fact.rest));
    assert(!disc.has_active_before_work());
    NativeDiscovery::Writer after_write = fact;
    after_write.recording = Recording{ 0x100, 1, 3 };
    assert(disc.request_known_rest(after_write, 0, cands));
    assert(disc.has_active_before_work());
}

static void test_disabled_intents_excluded_while_enabled_skip_only_kept()
{
    auto registry = std::make_shared<NativeProfileRegistry>();
    NativeDiscovery disc(registry);

    NativeMeshIntent disabled_regular{};
    disabled_regular.object_guid = 2001;
    disabled_regular.content_hash = 0x11111111u;
    disabled_regular.enabled = false;
    disabled_regular.skip_only = false;
    disabled_regular.components.push_back(NativeIndexWindow{ 0, 0, 30 });

    NativeMeshIntent disabled_skip{};
    disabled_skip.object_guid = 2002;
    disabled_skip.content_hash = 0x22222222u;
    disabled_skip.enabled = false;
    disabled_skip.skip_only = true;
    disabled_skip.components.push_back(NativeIndexWindow{ 0, 0, 30 });

    // Disabled intents alone must NOT keep discovery interested.
    const auto none_enabled = filter_discovery_intents({ disabled_regular, disabled_skip });
    assert(none_enabled.empty());
    disc.set_intents(none_enabled);
    assert(!disc.interested());
    assert(!disc.has_active_before_work());

    // Enabled skip-only intent MUST still be passed to discovery so partial profile
    // resolution continues working.
    NativeMeshIntent enabled_skip = disabled_skip;
    enabled_skip.enabled = true;
    const auto with_enabled_skip = filter_discovery_intents({ disabled_regular, enabled_skip });
    assert(with_enabled_skip.size() == 1);
    disc.set_intents(with_enabled_skip);
    assert(disc.interested());
}

static void test_settled_cpu_rest_proof_retires_and_unpins_before_work()
{
    auto registry = std::make_shared<NativeProfileRegistry>();
    const std::vector<unsigned char> mod_bytes(120, 0x5Au);
    const std::uint32_t mod_hash = native_mesh_content_hash(mod_bytes);
    assert(registry->publish(make_profile(3001, mod_hash, 10)).inserted);

    NativeDiscovery disc(registry);
    NativeMeshIntent resolved_intent{};
    resolved_intent.object_guid = 3001;
    resolved_intent.content_hash = mod_hash;
    resolved_intent.enabled = true;
    resolved_intent.components.push_back(NativeIndexWindow{ 0, 0, 30 });
    disc.set_intents({ resolved_intent });
    assert(!disc.interested());
    assert(!disc.has_active_before_work());

    NativeDiscovery::Writer fact{};
    fact.recording = Recording{ 0x200, 1, 1 };
    fact.rest = NativeRange{ ResourceKey{ 0x4000, 1 }, 0, 120, 0xA0000 };
    fact.output = NativeRange{ ResourceKey{ 0x5000, 1 }, 0, 120, 0xB0000 };
    fact.first = 0;
    fact.count = 10;

    const std::uint64_t cands[] = { 120 };
    assert(disc.request_known_rest(fact, 0, cands));
    {
        auto reqs = disc.requests(fact.recording, NativeDiscovery::ReadPoint::rest_consumer);
        assert(reqs.size() == 1);
        assert(disc.provide_cpu(reqs[0]->id, mod_bytes));
    }
    disc.skin_forwarded(fact.recording, true);
    disc.submitted(fact.recording, 0xAAA, 1);

    // Clear forwarded writers first; settled CPU rest proof stays until content_bindings() consumes it.
    disc.publish();
    {
        const auto bindings = disc.content_bindings();
        assert(bindings.size() == 1);
        assert(bindings[0].second->object_guid == 3001);
        // Retired immediately once consumed under !interested() -> unpins BEFORE work.
        assert(!disc.has_active_before_work());
        // Still held by caller's shared_ptr -> publish() must wait until use_count() == 1.
        disc.publish();
        assert(disc.pending_counts().bytes == 1);
    }
    // Caller released shared_ptr -> next publish() reclaims the retired CPU rest proof.
    disc.publish();
    assert(disc.pending_counts().bytes == 0);
    assert(!disc.has_active_before_work());
}

static std::vector<unsigned char> g_test_catalog_blob;

static std::uint32_t test_read_catalog(void* out, std::uint64_t capacity, std::uint64_t* required)
{
    *required = g_test_catalog_blob.size();
    if (!out || capacity < g_test_catalog_blob.size()) return WWMI_RT_MOD_MORE;
    std::memcpy(out, g_test_catalog_blob.data(), g_test_catalog_blob.size());
    return WWMI_RT_MOD_OK;
}

// Supply a complete drawable triangle: a missing author resource must not
// accidentally make a negative draw-eligibility assertion pass.
static std::uint32_t test_read_resource(std::uint64_t, std::uint64_t, std::uint32_t index,
                                        void* out, std::uint64_t capacity, std::uint64_t* required)
{
    std::memset(out, 0, capacity);
    if (index == 0) {
        const float triangle[] = {0,0,0, 1,0,0, 0,1,0};
        assert(capacity == 120);
        std::memcpy(out, triangle, sizeof(triangle));
    } else if (index == 1) {
        assert(capacity == 80);
        for (unsigned i = 0; i < 10; ++i) static_cast<unsigned char*>(out)[8*i+4] = 255;
    } else {
        const std::uint32_t indices[] = {0, 1, 2};
        assert(index == 2 && capacity == sizeof(indices));
        std::memcpy(out, indices, sizeof(indices));
    }
    *required = capacity;
    return WWMI_RT_MOD_OK;
}

struct Spec {
    std::uint64_t key;
    std::uint32_t flags;
    std::uint32_t guid;
    std::uint32_t hash;
    const char*   name;
};

static void set_catalog(const std::vector<Spec>& specs, unsigned revision)
{
    auto append = [](std::vector<unsigned char>& buf, const void* src, std::size_t n) -> std::uint32_t {
        const auto off = static_cast<std::uint32_t>(buf.size());
        buf.resize(buf.size() + n);
        std::memcpy(buf.data() + off, src, n);
        return off;
    };
    auto append_u16 = [&](std::vector<unsigned char>& buf, const char* ascii) -> std::pair<std::uint32_t, std::uint32_t> {
        std::vector<std::uint16_t> utf16;
        for (const char* p = ascii; *p; ++p) utf16.push_back(static_cast<std::uint16_t>(*p));
        utf16.push_back(0);
        const std::uint32_t bytes = static_cast<std::uint32_t>(utf16.size() * sizeof(std::uint16_t));
        const std::uint32_t off = append(buf, utf16.data(), bytes);
        return { off, bytes };
    };

    std::vector<unsigned char> blob(sizeof(WWMI_RtModCatalog_v1), 0);
    std::vector<WWMI_RtMod_v1> mods;
    for (const auto& s : specs) {
        const auto [ns_off, ns_bytes] = append_u16(blob, s.name);
        WWMI_RtModComponent_v1 comp{};
        comp.component = 0;
        const WWMI_RtModDraw_v1 draw{3, 0, 0};
        comp.flags = WWMI_RT_COMPONENT_SELECTION_KNOWN;
        comp.draw_count = comp.canonical_vg_count = 1;
        comp.draws_offset = append(blob, &draw, sizeof(draw));
        comp.content_hash = s.hash;
        comp.native_index_first = 0;
        comp.native_index_count = 30;
        const std::uint32_t comp_off = append(blob, &comp, sizeof(comp));

        WWMI_RtMod_v1 mod{};
        mod.key = s.key;
        mod.revision = revision;
        mod.flags = s.flags;
        mod.object_guid = s.guid;
        mod.mesh_vertex_count = 10;
        mod.component_count = 1;
        mod.components_offset = comp_off;
        mod.namespace_offset = ns_off;
        mod.namespace_bytes = ns_bytes;
        WWMI_RtModResource_v1 resources[3]{};
        auto resource = [&](unsigned index, const char* name, unsigned stride, unsigned bytes) {
            const auto [off, len] = append_u16(blob, name);
            resources[index] = {index, WWMI_RT_RESOURCE_INITIAL_BYTES, stride, 0, bytes, off, len};
        };
        resource(0, "ResourcePositionBuffer", 12, 120);
        resource(1, "ResourceBlendBuffer", 8, 80);
        resource(2, "ResourceIndexBuffer", 4, 12);
        mod.resource_count = 3;
        mod.resources_offset = append(blob, resources, sizeof(resources));
        mods.push_back(mod);
    }
    const std::uint32_t mods_off = append(blob, mods.data(), mods.size() * sizeof(WWMI_RtMod_v1));

    WWMI_RtModCatalog_v1 hdr{};
    hdr.struct_size = sizeof(hdr);
    hdr.abi_version = 1;
    hdr.bytes = blob.size();
    hdr.load_generation = 1;
    hdr.revision = revision;
    hdr.mod_count = static_cast<std::uint32_t>(mods.size());
    hdr.mods_offset = mods_off;
    std::memcpy(blob.data(), &hdr, sizeof(hdr));
    g_test_catalog_blob = std::move(blob);

}

static void test_pack_source_refresh_filters_disabled_and_keeps_enabled_skip_only()
{
    const std::vector<Spec> specs = {
        { 1, 0u, 4001u, 0xAAAA0001u, "disabled_regular" },
        { 2, WWMI_RT_MOD_SKIP_ONLY, 4002u, 0xAAAA0002u, "disabled_skip" },
        { 3, WWMI_RT_MOD_ENABLED | WWMI_RT_MOD_SKIP_ONLY, 4003u, 0xAAAA0003u, "enabled_skip" },
        { 4, WWMI_RT_MOD_ENABLED, 4004u, 0xAAAA0004u, "enabled_regular" },
    };

    set_catalog(specs, 1);
    auto registry = std::make_shared<NativeProfileRegistry>();
    PackSource source(registry, &test_read_catalog, &test_read_resource);
    const PackCatalog cat = source.refresh(PackCatalog{});

    // Disabled mods must be excluded from intents while enabled skip-only & regular mods remain.
    assert(cat.status.size() == 4);
    assert(cat.status[0].reason == "Mod geometry disabled");
    assert(cat.status[1].reason == "Mod geometry disabled");
    assert(cat.status[2].reason == "auxiliary skip-only mesh");
    assert(cat.intents.size() == 2);
    assert(cat.intents[0].object_guid == 4003u && cat.intents[0].enabled && cat.intents[0].skip_only);
    assert(cat.intents[1].object_guid == 4004u && cat.intents[1].enabled && !cat.intents[1].skip_only);

    // Passing PackCatalog::intents directly into NativeDiscovery keeps it interested only for enabled mods.
    NativeDiscovery disc(registry);
    disc.set_intents(cat.intents);
    assert(disc.interested());
}

// The first BLAS establishes the rest-range hint. Submit the same mesh again
// so discovery can request its rest bytes without a pre-existing profile.
static std::vector<NativeDiscovery::Detection> submit_mesh(
    NativeDiscovery& disc, const std::vector<unsigned char>& rest, unsigned serial,
    const NativeMeshIntent* next_intent = nullptr)
{
    NativeDiscovery::Writer writer{};
    writer.recording = Recording{0x100, 1, serial};
    writer.rest = NativeRange{{0x200, 1}, 0, 120, 0x80000};
    writer.output = NativeRange{{0x300, 1}, 0, 120, 0x90000};
    writer.count = 10;
    // Upload fresh bytes before each use of these synthetic allocations.
    disc.written(writer.rest);
    disc.written(writer.output);
    NativeDiscovery::Geometry g{};
    g.vertices = writer.output;
    g.indices = NativeRange{{0x400, 1}, 0, 120, 0xA0000};
    g.vertex_address = g.vertices.base;
    g.index_address = g.indices.base;
    g.ib_resource_bytes = g.indices.bytes;
    g.vertices_count = writer.count;
    g.index_count = 30;
    g.layout_confirmed = true;
    std::vector<unsigned char> indices(g.indices.bytes);
    for (std::uint32_t i = 0; i < g.index_count; ++i) {
        const std::uint32_t index = i % writer.count;
        std::memcpy(indices.data() + 4 * i, &index, sizeof(index));
    }

    const auto rec = writer.recording;
    const auto id = disc.skin(writer);
    const auto pending = disc.requests(rec, NativeDiscovery::ReadPoint::rest_consumer);
    if (!next_intent)
        for (const auto& req : pending) assert(disc.provide_cpu(req->id, rest));
    if (id) disc.skin_forwarded(rec, true);
    const auto build = disc.build(rec, 0xB0000, {g});
    for (const auto& req : disc.requests(rec, NativeDiscovery::ReadPoint::index_consumer))
        assert(disc.provide_cpu(req->id, indices));
    if (build) disc.build_forwarded(rec, build->address);
    assert(disc.publish().empty()); // forwarding alone does not prove submission
    disc.submitted(rec, 0xAAA, serial);
    if (next_intent) {
        assert(pending.size() == 1 && disc.pending_counts().builds);
        const auto request = pending.front()->id;
        disc.signalled(request, 0xAAA, 0xBBB, serial);
        assert(disc.publish().empty()); // GPU data is still outstanding
        if (next_intent->wants_discovery()) disc.set_intents({*next_intent});
        else disc.set_intents({});
        assert(disc.completed(request, 0xBBB, serial, rest));
    }
    return disc.publish();
}

static void test_late_geometry(const std::filesystem::path& archive_path)
{
    std::vector<unsigned char> rest(120);
    for (unsigned i = 0; i < 10; ++i) {
        const float pos[] = {float(i), float(i * i), 0.f};
        std::memcpy(rest.data() + i * 12, pos, sizeof(pos));
    }
    const auto hash = native_mesh_content_hash(rest);
    auto other = rest;
    const float z = 1.f;
    std::memcpy(other.data() + 8, &z, sizeof(z));
    const auto other_hash = native_mesh_content_hash(other);
    assert(hash != other_hash);
    constexpr unsigned enabled = WWMI_RT_MOD_ENABLED;
    const auto catalog = [&](unsigned revision, unsigned a, unsigned b, unsigned c) {
        set_catalog({{1, a, 101, hash, "first"}, {2, b, 101, hash, "alternative"},
                     {3, c, 102, other_hash, "independent"}}, revision);
    };

    // Start from the same late upload in each state. No archived profile,
    // unrelated active Mod, or forced discovery can satisfy this test.
    using wwmi::rt_mod::catalog_flags;
    const auto waiting = catalog_flags(false, false, false, -1000.f, 0.f);
    assert(waiting == WWMI_RT_MOD_PENDING_REGISTRATION);
    assert(catalog_flags(false, false, true, -1000.f, 0.f) == WWMI_RT_MOD_SKIP_ONLY);
    assert(catalog_flags(false, true, false, 7.f, 1.f) == enabled);
    for (const auto flags : {catalog_flags(true, false, false, -1000.f, 0.f),
                             catalog_flags(true, true, false, 7.f, 1.f),
                             catalog_flags(false, false, false, 7.f, 0.f),
                             catalog_flags(false, false, false, -1.f, 0.f),
                             catalog_flags(false, false, false, -1000.f, -1.f)}) assert(!flags);
    for (const auto flags : {0u, waiting}) {
        auto registry = std::make_shared<NativeProfileRegistry>();
        PackSource source(registry, test_read_catalog, test_read_resource);
        NativeDiscovery disc(registry);
        set_catalog({{1, enabled, 101, hash, "late"}}, 1);
        auto cat = source.refresh({});
        disc.set_intents(cat.intents);
        set_catalog({{1, flags, 101, hash, "late"}}, 2);
        cat = source.refresh(cat);
        disc.set_intents(cat.intents);
        assert(cat.packs.empty());
        assert(submit_mesh(disc, rest, 1).empty());
        const auto events = submit_mesh(disc, rest, 2);
        assert(events.size() == (flags == waiting ? 1u : 0u));
        if (flags == waiting) {
            assert(events.front().load_generation == cat.load_generation);
            assert(events.front().object_guid == 101 && events.front().content_hash == hash);
        }
        assert(disc.publish().empty()); // never signal the same proof twice
        cat = source.refresh(cat);
        assert(cat.packs.empty());
        const auto total = disc.diagnostics().total;
        if (flags != waiting) {
            assert(!flags && cat.intents.empty() && !disc.interested());
            assert(!total.skin_facts && !total.builds && !total.rest_requests &&
                   !total.index_requests && !total.published);
            continue;
        }
        assert(cat.intents.size() == 1 && cat.intents.front().pending_registration);
        assert(!cat.intents.front().enabled && cat.intents.front().wants_discovery());
        assert(total.published == 1 && total.rest_requests && total.index_requests);
        assert(!disc.interested());
        set_catalog({{1, catalog_flags(false, true, false, 7.f, 1.f), 101, hash, "late"},
                     {2, waiting, 101, hash, "pending"}}, 3);
        cat = source.refresh(cat);
        assert(cat.packs.size() == 1 && cat.packs.front()->key == 1);
        assert(cat.packs.front()->native->content_hash == hash);
        set_catalog({{1, catalog_flags(true, true, false, 7.f, 1.f), 101, hash, "late"}}, 4);
        cat = source.refresh(cat);
        assert(cat.intents.empty() && cat.packs.empty());
    }

    // Registration must identify the matching variant, not the first
    // intent sharing its GUID and index window.
    {
        auto registry = std::make_shared<NativeProfileRegistry>();
        PackSource source(registry, test_read_catalog, test_read_resource);
        NativeDiscovery disc(registry);
        set_catalog({{1, waiting, 101, hash, "first"}, {2, waiting, 101, other_hash, "variant"}}, 1);
        auto intents = source.refresh({}).intents;
        for (auto& intent : intents) intent.load_generation = 17;
        disc.set_intents(intents);
        assert(submit_mesh(disc, other, 1).empty());
        const auto events = submit_mesh(disc, other, 2);
        assert(events.size() == 1 && events.front().load_generation == 17);
        assert(events.front().object_guid == 101 && events.front().content_hash == other_hash);
        assert(disc.interested());
        assert(submit_mesh(disc, other, 3).empty());
        assert(submit_mesh(disc, other, 4).empty());
    }

    // A late GPU completion may still arrive after withdrawal/reload.
    // A selection-only change must preserve the same in-flight claim.
    for (bool withdraw : {false, true}) {
        for (bool reload : {false, true}) {
            if (withdraw && reload) continue;
            auto registry = std::make_shared<NativeProfileRegistry>();
            PackSource source(registry, test_read_catalog, test_read_resource);
            NativeDiscovery disc(registry);
            set_catalog({{1, waiting, 101, hash, "delayed"}}, 1);
            auto cat = source.refresh({});
            disc.set_intents(cat.intents);
            submit_mesh(disc, rest, 1);
            auto next = cat.intents.at(0);
            ++next.mod_revision;
            if (reload) ++next.load_generation;
            if (withdraw) next = {};
            const auto events = submit_mesh(disc, rest, 2, &next);
            assert(events.size() == (!withdraw && !reload ? 1u : 0u));
            assert(!disc.pending_counts().builds);
            assert(disc.diagnostics().total.published == (!withdraw && !reload ? 1u : 0u));
        }
    }

    // Two meshes share GUID and index window. Each must resolve only its
    // own bytes, even when a second claimant conflicts with the first mesh.
    {
        auto registry = std::make_shared<NativeProfileRegistry>();
        PackSource source(registry, test_read_catalog, test_read_resource);
        NativeDiscovery disc(registry);
        const Spec first{1, enabled, 101, hash, "first"};
        const Spec variant{2, enabled, 101, other_hash, "variant"};
        set_catalog({first, variant}, 1);
        auto cat = source.refresh({});
        disc.set_intents(cat.intents);
        submit_mesh(disc, other, 1);
        submit_mesh(disc, other, 2);
        cat = source.refresh(cat);
        assert(cat.packs.size() == 1 && cat.packs.front()->key == variant.key);
        assert(cat.packs.front()->native->content_hash == other_hash);
        disc.set_intents(cat.intents);
        submit_mesh(disc, rest, 3);
        submit_mesh(disc, rest, 4);
        cat = source.refresh(cat);
        assert(cat.packs.size() == 2);
        for (const auto& pack : cat.packs) {
            assert(pack->native->content_hash == (pack->key == first.key ? hash : other_hash));
            assert(pack->components.at(0).index_count == 3);
        }
        set_catalog({first, variant, {3, enabled, 101, hash, "duplicate"}}, 2);
        cat = source.refresh(cat);
        assert(cat.packs.size() == 1 && cat.packs.front()->key == variant.key);
        assert(cat.status[0].reason == cat.status[2].reason);
    }

    // Same late mesh, but one claimant stays enabled. No other mesh, archive
    // or forced discovery is needed for this positive control.
    {
        auto registry = std::make_shared<NativeProfileRegistry>();
        PackSource source(registry, test_read_catalog, test_read_resource);
        NativeDiscovery disc(registry);
        catalog(1, enabled, 0, 0);
        auto cat = source.refresh({});
        disc.set_intents(cat.intents);
        submit_mesh(disc, rest, 1);
        assert(submit_mesh(disc, rest, 2).empty()); // already enabled
        assert(disc.diagnostics().total.published == 1);
        assert(source.refresh(cat).native_revision == 1);
        assert(NativeProfileRegistry::resolve(registry->snapshot(), cat.intents.at(0)).match ==
               NativeProfileRegistry::Match::unique);
    }

    // A zero flags snapshot is explicitly disabled, even with a warm archive.
    for (bool warm : {false, true}) {
        if (warm && archive_path.empty()) break;
        auto registry = std::make_shared<NativeProfileRegistry>();
        NativeProfileArchive archive(archive_path);
        assert(archive.import(registry).empty());
        assert(registry->snapshot()->profiles.size() == (warm ? 2u : 0u));
        PackSource source(registry, test_read_catalog, test_read_resource);
        NativeDiscovery disc(registry);
        PackCatalog cat;
        auto refresh = [&]() {
            cat = source.refresh(cat);
            disc.set_intents(cat.intents);
        };
        catalog(1, enabled, enabled, enabled);
        refresh();
        assert(cat.intents.size() == 3);
        assert(cat.status[0].reason == "native fallback: multiple enabled Mods claim this game object");
        assert(cat.status[1].reason == cat.status[0].reason);
        assert(disc.diagnostics().enabled_missing_intents == (warm ? 0u : 3u));
        const auto original = cat.intents;

        catalog(2, 0, 0, 0);
        refresh();
        assert(cat.intents.empty() && !disc.interested());
        for (const auto& status : cat.status) assert(status.reason == "Mod geometry disabled");
        submit_mesh(disc, rest, 1);
        submit_mesh(disc, rest, 2);
        const auto late = disc.diagnostics().total;
        assert(!late.skin_facts && !late.builds && !late.published);
        const auto match = [&](unsigned index) {
            return NativeProfileRegistry::resolve(registry->snapshot(), original[index]).match;
        };
        using Match = NativeProfileRegistry::Match;
        assert(match(0) == (warm ? Match::unique : Match::missing));

        // The other object has identical index windows. Only its own bytes
        // can publish its identity; it cannot publish the pending pair.
        catalog(3, 0, 0, enabled);
        refresh();
        assert(cat.intents.size() == 1 && cat.intents[0].object_guid == 102);
        submit_mesh(disc, rest, 3);
        submit_mesh(disc, rest, 4);
        assert(!disc.diagnostics().total.published);
        if (!warm) assert(disc.diagnostics().total.rejected[unsigned(NativeDiscovery::Failure::content_hash)] > 0);
        assert(match(2) == (warm ? Match::unique : Match::missing));
        submit_mesh(disc, other, 5);
        submit_mesh(disc, other, 6);
        assert(match(2) == Match::unique);
        assert(match(0) == (warm ? Match::unique : Match::missing));

        catalog(4, enabled, enabled, enabled);
        refresh();
        assert(disc.diagnostics().enabled_missing_intents == (warm ? 0u : 2u));
        submit_mesh(disc, rest, 7);
        submit_mesh(disc, rest, 8);
        refresh();
        assert(!disc.interested() && cat.native_revision == 2);
        assert(match(0) == Match::unique && match(1) == Match::unique);
        assert(cat.status[0].reason == "native fallback: multiple enabled Mods claim this game object");
        assert(cat.status[1].reason == cat.status[0].reason);
        assert(cat.packs.size() == 1 && cat.packs.front()->key == 3);
        const auto total = disc.diagnostics().total;
        assert(total.published == (warm ? 0u : 2u));
        if (!warm) assert(total.submitted_builds && total.rest_requests && total.index_requests);
        catalog(5, enabled, 0, 0);
        refresh();
        assert(cat.intents.size() == 1 && cat.intents[0].mod_key == 1);
        assert(!disc.interested() && match(0) == Match::unique);
        if (!warm && !archive_path.empty()) assert(archive.append(registry->snapshot()).empty());
    }
}

int main(int argc, char** argv)
{
    test_settled_rest_proof_unpins_before_work_without_reprobe_loop();
    test_disabled_intents_excluded_while_enabled_skip_only_kept();
    test_settled_cpu_rest_proof_retires_and_unpins_before_work();
    test_pack_source_refresh_filters_disabled_and_keeps_enabled_skip_only();
    namespace fs = std::filesystem;
    fs::path archive_path;
    if (argc > 1) {
        // Only the Python harness opts into disk I/O. Never accept a user
        // archive path or reuse a directory from a previous invocation.
        const auto cwd = fs::current_path();
        if (argc != 2 || std::string_view(argv[1]) != "--archive" ||
            !fs::equivalent(cwd.parent_path(), fs::temp_directory_path()) ||
            !cwd.filename().string().starts_with("wwmi-native-test-") ||
            !fs::create_directory(cwd / "archive")) return 2;
        archive_path = cwd / "archive" / "profiles.v2";
    }
    test_late_geometry(archive_path);
    std::puts("OK: test_native_discovery_work_mask");
    return 0;
}
