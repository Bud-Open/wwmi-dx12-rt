#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace wwmi_struct_tex {

constexpr int kPatches = 5;

struct PatchSig {
    uint8_t              codec = 0;
    uint8_t              nch = 0;
    uint32_t             pw = 0;
    uint32_t             ph = 0;
    std::vector<uint8_t> px;
    double               rgb_mean[3]{};
    double               rgb_std[3]{};
    bool                 valid = false;

    bool is_flat() const
    {
        return (std::max)({ rgb_std[0], rgb_std[1], rgb_std[2] }) < 3.0;
    }
};

// Compare two 5-patch signatures -> (rgb_ssim, rgb_hist_sim), matching tools/migrate_hash_free.py.
inline std::pair<double, double> ComparePatchSigs(const PatchSig& a, const PatchSig& b)
{
    if (!a.valid || !b.valid || !a.pw || !a.ph || !b.pw || !b.ph) return { -1.0, 0.0 };
    const uint32_t pw = (std::min)(a.pw, b.pw);
    const uint32_t ph = (std::min)(a.ph, b.ph);
    const uint32_t nch = (std::min)(a.nch, b.nch);
    if (!pw || !ph || !nch || (a.pw % pw) || (a.ph % ph) || (b.pw % pw) || (b.ph % ph)) return { -1.0, 0.0 };

    auto downsample = [&](const PatchSig& s) -> std::vector<float> {
        const uint32_t fx = s.pw / pw;
        const uint32_t fy = s.ph / ph;
        std::vector<float> out(static_cast<size_t>(kPatches) * pw * ph * nch, 0.f);
        for (int k = 0; k < kPatches; ++k) {
            for (uint32_t y = 0; y < s.ph; ++y) {
                const uint32_t dy = y / fy;
                for (uint32_t x = 0; x < s.pw; ++x) {
                    const uint32_t dx = x / fx;
                    const size_t   si = ((static_cast<size_t>(k) * s.ph + y) * s.pw + x) * s.nch;
                    const size_t   di = ((static_cast<size_t>(k) * ph + dy) * pw + dx) * nch;
                    for (uint32_t c = 0; c < nch; ++c) out[di + c] += static_cast<float>(s.px[si + c]);
                }
            }
        }
        const float inv = 1.f / static_cast<float>(fx * fy);
        if (fx != 1 || fy != 1)
            for (float& v : out) v *= inv;
        return out;
    };

    const std::vector<float> va = downsample(a);
    const std::vector<float> vb = downsample(b);
    const size_t             n = static_cast<size_t>(kPatches) * pw * ph;
    const double             c1 = (0.01 * 255.0) * (0.01 * 255.0);
    const double             c2 = (0.03 * 255.0) * (0.03 * 255.0);

    double ssim_sum = 0.0;
    double hist_sum = 0.0;
    int    active_ch = 0;
    const uint32_t ch_limit = (std::min)(nch, 3u);
    for (uint32_t c = 0; c < ch_limit; ++c) {
        uint32_t ha[32]{};
        uint32_t hb[32]{};
        double   sa = 0.0, sb = 0.0, saa = 0.0, sbb = 0.0, sab = 0.0;
        for (size_t i = 0; i < n; ++i) {
            const double x = va[i * nch + c];
            const double y = vb[i * nch + c];
            ++ha[(std::min)(31, static_cast<int>(x) >> 3)];
            ++hb[(std::min)(31, static_cast<int>(y) >> 3)];
            sa += x;
            sb += y;
            saa += x * x;
            sbb += y * y;
            sab += x * y;
        }
        const double ma = sa / static_cast<double>(n);
        const double mb = sb / static_cast<double>(n);
        const double vaa = (std::max)(0.0, saa / static_cast<double>(n) - ma * ma);
        const double vbb = (std::max)(0.0, sbb / static_cast<double>(n) - mb * mb);
        if (vaa < 1.0 && vbb < 1.0) continue;
        const double cov = sab / static_cast<double>(n) - ma * mb;
        const double ssim = ((2.0 * ma * mb + c1) * (2.0 * cov + c2)) /
            ((ma * ma + mb * mb + c1) * (vaa + vbb + c2));
        uint32_t inter = 0;
        for (int b_i = 0; b_i < 32; ++b_i) inter += (std::min)(ha[b_i], hb[b_i]);
        ssim_sum += ssim;
        hist_sum += static_cast<double>(inter) / static_cast<double>(n);
        ++active_ch;
    }
    if (!active_ch) return { -1.0, 0.0 };
    return { ssim_sum / active_ch, hist_sum / active_ch };
}

// Exact maximum-weight 1-to-1 bipartite matching (branch-and-bound over small component graphs).
inline std::vector<int> SolveMaxWeightAssignment(
    size_t n_left, size_t n_right, const std::vector<std::vector<std::pair<int, double>>>& adj_sorted)
{
    std::vector<int> best_assign(n_left, -1);
    if (!n_left || !n_right) return best_assign;

    std::vector<double> suffix_ub(n_left + 1, 0.0);
    for (size_t i = n_left; i-- > 0;) {
        const double top = adj_sorted[i].empty() ? 0.0 : adj_sorted[i][0].second;
        suffix_ub[i] = suffix_ub[i + 1] + (top > 0.0 ? top : 0.0);
    }

    double           best_score = -1.0;
    std::vector<int> cur(n_left, -1);
    std::vector<uint8_t> used(n_right, 0);

    auto dfs = [&](auto&& self, size_t i, double score) -> void {
        if (score + suffix_ub[i] <= best_score + 1e-12) return;
        if (i == n_left) {
            if (score > best_score) {
                best_score = score;
                best_assign = cur;
            }
            return;
        }
        const size_t lim = (std::min)(adj_sorted[i].size(), size_t(10));
        for (size_t k = 0; k < lim; ++k) {
            const int    j = adj_sorted[i][k].first;
            const double w = adj_sorted[i][k].second;
            if (j < 0 || static_cast<size_t>(j) >= n_right || used[j] || w <= 0.0) continue;
            used[j] = 1;
            cur[i] = j;
            self(self, i + 1, score + w);
            cur[i] = -1;
            used[j] = 0;
        }
        self(self, i + 1, score);
    };
    dfs(dfs, 0, 0.0);
    return best_assign;
}

struct CandEval {
    int    ri = -1;
    double ssim = -1.0;
    double hist = 0.0;
    double combined = 0.0;
    bool   exact_fmt = false;
    bool   exclusive = false;
    bool   is_flat = false;
};

struct PatchColor {
    std::array<double, 3> mean{};
    std::array<std::array<double, 32>, 3> hist{};
};

using PatchColors = std::array<PatchColor, kPatches>;

inline PatchColors DescribePatches(const PatchSig& sig)
{
    PatchColors colors{};
    if (!sig.valid || sig.nch < 3 || !sig.pw || !sig.ph) return colors;

    const size_t n = static_cast<size_t>(sig.pw) * sig.ph;
    if (sig.px.size() < colors.size() * n * sig.nch) return colors;
    for (size_t k = 0; k < colors.size(); ++k) {
        auto& p = colors[k];
        for (size_t i = 0; i < n; ++i) {
            for (size_t c = 0; c < 3; ++c) {
                const auto v = sig.px[(k * n + i) * sig.nch + c];
                p.mean[c] += v;
                ++p.hist[c][v >> 3];
            }
        }
        for (size_t c = 0; c < 3; ++c) {
            p.mean[c] /= n;
            for (double& count : p.hist[c]) count /= n;
        }
    }
    return colors;
}

inline double MeanDistance(const PatchColor& a, const PatchColor& b)
{
    return (std::abs(a.mean[0] - b.mean[0]) + std::abs(a.mean[1] - b.mean[1]) +
               std::abs(a.mean[2] - b.mean[2])) / 3.0;
}

inline double HistogramIntersection(const PatchColor& a, const PatchColor& b)
{
    double inter = 0.0;
    for (size_t c = 0; c < 3; ++c)
        for (size_t i = 0; i < 32; ++i)
            inter += (std::min)(a.hist[c][i], b.hist[c][i]);
    return inter / 3.0;
}

inline bool BlankPatch(const PatchColor& p)
{
    return p.mean[0] + p.mean[1] + p.mean[2] == 0.0;
}

inline bool IsTwinSimilarity(std::pair<double, double> score)
{
    return score.first >= 0.85 || score.second >= 0.90;
}

struct TwinGroups {
    std::vector<size_t> cluster;
    std::vector<unsigned> active_patches;
    std::vector<std::optional<PatchColors>> colors; // populated only for twin members
};

template <class SameExclusiveFormat>
TwinGroups FindTwinGroups(const std::vector<const PatchSig*>& sigs, SameExclusiveFormat same_format)
{
    TwinGroups groups;
    groups.cluster.resize(sigs.size());
    groups.active_patches.resize(sigs.size());
    groups.colors.resize(sigs.size());

    auto root = [&](size_t i) {
        while (groups.cluster[i] != i) i = groups.cluster[i];
        return i;
    };
    for (size_t i = 0; i < sigs.size(); ++i) {
        groups.cluster[i] = i;
        if (!sigs[i] || !sigs[i]->valid || sigs[i]->is_flat()) continue;
        for (size_t j = 0; j < i; ++j) {
            if (!same_format(i, j) || !sigs[j] || !sigs[j]->valid || sigs[j]->is_flat()) continue;
            if (!IsTwinSimilarity(ComparePatchSigs(*sigs[i], *sigs[j]))) continue;

            if (!groups.colors[i]) groups.colors[i] = DescribePatches(*sigs[i]);
            if (!groups.colors[j]) groups.colors[j] = DescribePatches(*sigs[j]);
            const size_t ri = root(i), rj = root(j);
            groups.cluster[rj] = ri;
            unsigned& active = groups.active_patches[ri];
            active |= groups.active_patches[rj];
            for (int k = 0; k < kPatches; ++k) {
                const auto& a = (*groups.colors[i])[k];
                const auto& b = (*groups.colors[j])[k];
                if (!BlankPatch(a) && !BlankPatch(b) &&
                    (MeanDistance(a, b) >= 6.0 || HistogramIntersection(a, b) <= 0.80))
                    active |= 1u << k;
            }
        }
    }
    for (size_t i = 0; i < sigs.size(); ++i) groups.cluster[i] = root(i);
    return groups;
}

inline double DifferingPatchBonus(const PatchColors& obs, const PatchColors& cand, unsigned active)
{
    double sum = 0.0;
    unsigned count = 0;
    for (int k = 0; k < kPatches; ++k) {
        if (!(active & (1u << k)) || BlankPatch(obs[k]) || BlankPatch(cand[k])) continue;
        const auto& a = obs[k];
        const auto& b = cand[k];
        const double dg = a.mean[1] - b.mean[1];
        const double chroma = (std::abs(a.mean[0] - b.mean[0] - dg) +
                                  std::abs(a.mean[2] - b.mean[2] - dg)) / 2.0;
        sum += 0.45 / (1.0 + MeanDistance(a, b) / 24.0) +
            0.35 / (1.0 + chroma / 16.0) + 0.20 * HistogramIntersection(a, b);
        ++count;
    }
    return count ? 0.08 * sum / count : 0.0;
}

inline constexpr double kDirectSsim = 0.75;

// True when candidate `ri` is already assigned in this component solve to a *different* row `gj`
// with direct high-SSIM proof (`ssim >= kDirectSsim`). Used to exclude already-proven owners from
// acting as local rivals against weaker competing rows, and to revoke stale weak bindings.
inline bool IsClaimedByOtherDirectSsim(
    size_t gi, int ri,
    const std::vector<std::vector<CandEval>>& evals,
    const std::vector<int>& assigned)
{
    if (ri < 0) return false;
    for (size_t gj = 0; gj < assigned.size(); ++gj) {
        if (gj == gi || assigned[gj] != ri) continue;
        for (const auto& ev : evals[gj]) {
            if (ev.ri == ri) {
                if (ev.ssim >= kDirectSsim) return true;
                break;
            }
        }
    }
    return false;
}

// True when a proven-slot entry recorded under `slot_source_lod` (0 for legacy unattributed rows)
// belongs to the displaced visual key `revoked_lod` and should be erased without harming a direct
// owner that proved a different shader slot for the same mod DDS.
inline bool ShouldRevokeSlotForSource(uint32_t slot_source_lod, uint32_t revoked_lod) noexcept
{
    return slot_source_lod == 0u || slot_source_lod == revoked_lod;
}

// True when a non-exclusive candidate already strongly owned by another component (`owner_comp != job_comp`)
// for a different texture key (`owner_key != obs_key`) should be excluded from this row's candidate pool.
// A direct high-SSIM match (`!flat && ssim >= kDirectSsim`) is never excluded: streaming mip upgrades
// (e.g. 512px -> 1024px -> 2048px) of a shared native texture carry different mip hashes across components
// and must still match their true shared DDS regardless of worker order or which mip populated strong_owners.
inline bool ShouldExcludeCrossCompStrongOwner(
    bool exclusive, bool flat, double ssim,
    int owner_comp, uint32_t owner_key,
    int job_comp, uint32_t obs_key) noexcept
{
    if (exclusive) return false;
    if (owner_comp == job_comp || owner_key == obs_key) return false;
    return flat || ssim < kDirectSsim;
}

inline double TwinRankWeight(const CandEval& ev, const std::vector<CandEval>& row,
    const TwinGroups& twins, const PatchSig& ref, std::optional<PatchColors>& ref_colors)
{
    const size_t group = twins.cluster[ev.ri];
    const unsigned active = twins.active_patches[group];
    if (!active) return ev.combined;

    // Use color only to separate weak twins, and don't leapfrog better unrelated matches.
    double limit = 0.08;
    for (const auto& other : row) {
        if (twins.cluster[other.ri] == group) {
            if (other.ssim >= kDirectSsim) return ev.combined;
        } else if (other.combined >= ev.combined) {
            limit = (std::min)(limit, (other.combined - ev.combined) * 0.5);
        }
    }
    if (limit == 0.0) return ev.combined;
    if (!ref_colors) ref_colors = DescribePatches(ref);
    return ev.combined + (std::min)(limit, DifferingPatchBonus(*ref_colors, *twins.colors[ev.ri], active));
}

inline bool PreferTwinOwner(const CandEval& a, uint32_t dim_a, const CandEval& b, uint32_t dim_b)
{
    if ((a.ssim >= kDirectSsim) != (b.ssim >= kDirectSsim)) return a.ssim >= kDirectSsim;
    if (dim_a && dim_b) {
        if (dim_a / 2 >= dim_b) return true;
        if (dim_b / 2 >= dim_a) return false;
    }
    return a.combined > b.combined + 1e-6 ||
        (std::abs(a.combined - b.combined) <= 1e-6 && a.ssim >= b.ssim);
}

struct VisualAssignment {
    std::vector<int> assigned;
    std::vector<std::vector<uint8_t>> blocked;
};

// Evals are in descending raw combined-score order. Affinity affects assignment only.
template <class Cooccurs>
VisualAssignment SolveVisualAssignment(const std::vector<std::vector<CandEval>>& evals,
    const std::vector<PatchSig>& refs, const std::vector<uint32_t>& dims, const TwinGroups& twins,
    Cooccurs cooccurs)
{
    const size_t nr = twins.cluster.size(), ng = evals.size();
    VisualAssignment result{ {}, std::vector(ng, std::vector<uint8_t>(nr)) };
    auto& assigned = result.assigned;
    std::vector<std::vector<std::pair<int, double>>> adj(ng);
    for (size_t gi = 0; gi < ng; ++gi) {
        std::optional<PatchColors> ref_colors;
        for (const auto& ev : evals[gi])
            if (!ev.is_flat && ev.combined > 0.0)
                adj[gi].emplace_back(ev.ri, TwinRankWeight(ev, evals[gi], twins, refs[gi], ref_colors));
        if (ref_colors)
            std::stable_sort(adj[gi].begin(), adj[gi].end(),
                [](const auto& a, const auto& b) { return a.second > b.second; });
    }

    auto eval_of = [&](size_t gi, int ri) -> const CandEval& {
        const auto& row = evals[gi];
        return *std::find_if(row.begin(), row.end(), [&](const CandEval& ev) { return ev.ri == ri; });
    };
    auto prune_conflicts = [&]() {
        bool pruned = false;
        for (size_t gi = 0; gi < ng; ++gi) {
            const int ri = assigned[gi];
            if (ri < 0) continue;
            const size_t group = twins.cluster[ri];
            for (size_t gj = gi + 1; gj < ng; ++gj) {
                const int rj = assigned[gj];
                if (rj < 0 || ri == rj || twins.cluster[rj] != group || !cooccurs(gi, gj)) continue;
                const size_t loser = PreferTwinOwner(eval_of(gi, ri), dims[gi], eval_of(gj, rj), dims[gj]) ? gj : gi;
                for (size_t r = 0; r < nr; ++r)
                    if (twins.cluster[r] == group) result.blocked[loser][r] = 1;
                std::erase_if(adj[loser], [&](const auto& edge) { return result.blocked[loser][edge.first]; });
                assigned[loser] = -1;
                pruned = true;
                if (loser == gi) break;
            }
        }
        // An unassigned higher-priority row (e.g. a 2048px main diffuse) that co-occurs with
        // an assigned lower-priority row (e.g. a 512px auxiliary texture) holding its twin group
        // must evict the weaker holder so the next pass can reclaim the twin for the true owner,
        // provided the challenger outranks every co-occurring holder in that twin group.
        for (size_t gi = 0; gi < ng; ++gi) {
            if (assigned[gi] >= 0) continue;
            for (const auto& edge : adj[gi]) {
                const int    ri = edge.first;
                if (result.blocked[gi][ri]) continue;
                const size_t group = twins.cluster[ri];
                const auto&  ev_i = eval_of(gi, ri);
                bool         has_cooccur_holder = false;
                bool         beats_all = true;
                for (size_t gj = 0; gj < ng; ++gj) {
                    const int rj = assigned[gj];
                    if (rj < 0 || twins.cluster[rj] != group || !cooccurs(gi, gj)) continue;
                    has_cooccur_holder = true;
                    if (!PreferTwinOwner(ev_i, dims[gi], eval_of(gj, rj), dims[gj])) {
                        beats_all = false;
                        break;
                    }
                }
                if (!has_cooccur_holder || !beats_all) continue;
                for (size_t gj = 0; gj < ng; ++gj) {
                    const int rj = assigned[gj];
                    if (rj < 0 || twins.cluster[rj] != group || !cooccurs(gi, gj)) continue;
                    for (size_t r = 0; r < nr; ++r)
                        if (twins.cluster[r] == group) result.blocked[gj][r] = 1;
                    std::erase_if(adj[gj], [&](const auto& e) { return result.blocked[gj][e.first]; });
                    assigned[gj] = -1;
                    pruned = true;
                }
                break;
            }
        }
        return pruned;
    };

    // Reclaim freed twins before considering reuse. Even on the last pass, drop conflicts.
    for (size_t pass = 0; pass < ng * 2; ++pass) {
        assigned = SolveMaxWeightAssignment(ng, nr, adj);
        if (!prune_conflicts()) break;
    }

    // Singleton groups check same-candidate reuse; twin groups check all variants together.
    std::vector<std::vector<size_t>> holders(nr);
    for (size_t gi = 0; gi < ng; ++gi)
        if (assigned[gi] >= 0) holders[twins.cluster[assigned[gi]]].push_back(gi);
    for (size_t gi = 0; gi < ng; ++gi) {
        if (assigned[gi] >= 0) continue;
        for (const auto& edge : adj[gi]) {
            const int ri = edge.first;
            if (result.blocked[gi][ri]) continue;
            auto& occupied = holders[twins.cluster[ri]];
            if (std::any_of(occupied.begin(), occupied.end(), [&](size_t gj) { return cooccurs(gi, gj); }))
                continue;
            assigned[gi] = ri;
            occupied.push_back(gi);
            break;
        }
    }
    prune_conflicts();
    return result;
}

// True when two non-flat 5-patch signatures capture the same native texture at different
// streaming mip levels: high global SSIM + histogram similarity AND tight per-patch color
// and pixel agreement on their common downsampled grid (strictly tighter than FindTwinGroups'
// differing-patch threshold so distinct character forms/outfits are never merged).
inline bool AreSameTextureMips(const PatchSig& a, const PatchSig& b, double* out_ssim = nullptr)
{
    if (!a.valid || !b.valid || a.is_flat() || b.is_flat()) return false;
    const uint32_t pw = (std::min)(a.pw, b.pw);
    const uint32_t ph = (std::min)(a.ph, b.ph);
    const uint32_t nch = (std::min)(a.nch, b.nch);
    if (!pw || !ph || nch < 3 || (a.pw % pw) || (a.ph % ph) || (b.pw % pw) || (b.ph % ph)) return false;
    const size_t need_a = static_cast<size_t>(kPatches) * a.pw * a.ph * a.nch;
    const size_t need_b = static_cast<size_t>(kPatches) * b.pw * b.ph * b.nch;
    if (a.px.size() < need_a || b.px.size() < need_b) return false;

    const auto [ssim, hist] = ComparePatchSigs(a, b);
    if (ssim < 0.90 || hist < 0.85) return false;

    auto downsample_rgb = [&](const PatchSig& s) -> std::vector<float> {
        const uint32_t fx = s.pw / pw;
        const uint32_t fy = s.ph / ph;
        std::vector<float> out(static_cast<size_t>(kPatches) * pw * ph * 3, 0.f);
        for (int k = 0; k < kPatches; ++k) {
            for (uint32_t y = 0; y < s.ph; ++y) {
                const uint32_t dy = y / fy;
                for (uint32_t x = 0; x < s.pw; ++x) {
                    const uint32_t dx = x / fx;
                    const size_t   si = ((static_cast<size_t>(k) * s.ph + y) * s.pw + x) * s.nch;
                    const size_t   di = ((static_cast<size_t>(k) * ph + dy) * pw + dx) * 3;
                    for (uint32_t c = 0; c < 3; ++c) out[di + c] += static_cast<float>(s.px[si + c]);
                }
            }
        }
        const float inv = 1.f / static_cast<float>(fx * fy);
        if (fx != 1 || fy != 1)
            for (float& v : out) v *= inv;
        return out;
    };

    const std::vector<float> va = downsample_rgb(a);
    const std::vector<float> vb = downsample_rgb(b);
    const size_t             patch_px = static_cast<size_t>(pw) * ph;
    for (int k = 0; k < kPatches; ++k) {
        double       ma[3]{}, mb[3]{};
        double       abs_diff = 0.0;
        const size_t base = static_cast<size_t>(k) * patch_px * 3;
        for (size_t i = 0; i < patch_px; ++i) {
            for (size_t c = 0; c < 3; ++c) {
                const double xa = va[base + i * 3 + c];
                const double xb = vb[base + i * 3 + c];
                ma[c] += xa;
                mb[c] += xb;
                abs_diff += std::abs(xa - xb);
            }
        }
        for (size_t c = 0; c < 3; ++c) {
            ma[c] /= static_cast<double>(patch_px);
            mb[c] /= static_cast<double>(patch_px);
        }
        const bool blank_a = (ma[0] + ma[1] + ma[2] == 0.0);
        const bool blank_b = (mb[0] + mb[1] + mb[2] == 0.0);
        if (blank_a != blank_b) return false;
        if (blank_a) continue;
        const double mean_dist = (std::abs(ma[0] - mb[0]) + std::abs(ma[1] - mb[1]) + std::abs(ma[2] - mb[2])) / 3.0;
        const double mad = abs_diff / static_cast<double>(patch_px * 3);
        if (mean_dist > 5.0 || mad > 10.0) return false;
    }
    if (out_ssim) *out_ssim = ssim;
    return true;
}

// Find lower-resolution observations that are visually identical to a strictly higher-resolution
// (>=2x) non-co-occurring observation of the same format (unlinked streaming mip chains, e.g. on
// cold cache before CopyTextureRegion/sub-mip lineage is recorded).
// Returns `parent_idx[gi] = canonical_higher_res_idx` (or -1 if `gi` is a canonical observation).
template <class Cooccurs>
std::vector<int> FindVisualMipDuplicates(
    const std::vector<uint32_t>& vfmts,
    const std::vector<uint32_t>& dims,
    const std::vector<PatchSig>& refs,
    Cooccurs cooccurs)
{
    const size_t     n = refs.size();
    std::vector<int> parent_idx(n, -1);
    for (size_t gi = 0; gi < n; ++gi) {
        if (!dims[gi] || !refs[gi].valid || refs[gi].is_flat()) continue;
        int      best_parent = -1;
        uint32_t best_dim = 0;
        double   best_ssim = -1.0;
        for (size_t gj = 0; gj < n; ++gj) {
            if (gj == gi || vfmts[gj] != vfmts[gi]) continue;
            if (!dims[gj] || dims[gj] / 2 < dims[gi]) continue;
            if (cooccurs(gi, gj)) continue;
            double ssim = -1.0;
            if (!AreSameTextureMips(refs[gi], refs[gj], &ssim)) continue;
            if (best_parent < 0 || dims[gj] > best_dim || (dims[gj] == best_dim && ssim > best_ssim)) {
                best_parent = static_cast<int>(gj);
                best_dim = dims[gj];
                best_ssim = ssim;
            }
        }
        parent_idx[gi] = best_parent;
    }
    for (size_t gi = 0; gi < n; ++gi) {
        int cur = parent_idx[gi];
        for (int hop = 0; hop < 8 && cur >= 0 && parent_idx[cur] >= 0; ++hop)
            cur = parent_idx[cur];
        parent_idx[gi] = cur;
    }
    return parent_idx;
}

inline const char* VisualTier(const CandEval& chosen, unsigned excl_same_all, double margin,
    bool twin_pair, double non_twin_margin, bool has_rivals)
{
    if (chosen.ssim >= kDirectSsim) return "high_visual";
    if (excl_same_all == 1 && chosen.exclusive && chosen.exact_fmt && chosen.combined >= 0.15) return "high_unique";
    if (chosen.combined >= 0.45 && margin >= 0.08) return "high_visual";
    if (twin_pair && chosen.combined >= 0.12 && non_twin_margin >= 0.04) return "medium_twin";
    if (chosen.combined >= 0.28 &&
        (chosen.ssim >= 0.08 || chosen.hist >= 0.55 ||
            (chosen.exclusive && chosen.exact_fmt && chosen.hist >= 0.40 && margin >= 0.08)) &&
        (margin >= 0.03 || (!chosen.exact_fmt && chosen.hist >= 0.25 && margin >= 0.05)))
        return "medium_visual";
    if (!chosen.exact_fmt && chosen.exclusive &&
        ((!has_rivals && chosen.hist >= 0.20) ||
            (chosen.combined >= 0.22 && chosen.hist >= 0.35 && margin >= 0.06)))
        return has_rivals ? "medium_cross_bc" : "medium_cross_bc_unique";
    return nullptr;
}

struct CutoutMaskStats {
    uint64_t total = 0;
    uint64_t opaque = 0;
    uint64_t gray = 0;
    uint64_t white = 0;
    uint64_t black = 0;
    uint64_t dark = 0;
    uint64_t mid = 0;
};

inline void AccumulateCutoutTexel(CutoutMaskStats& st, uint8_t r, uint8_t g, uint8_t b, uint8_t a) noexcept
{
    ++st.total;
    if (a >= 245) ++st.opaque;
    const uint8_t mn = (std::min)({ r, g, b });
    const uint8_t mx = (std::max)({ r, g, b });
    if (static_cast<uint32_t>(mx - mn) <= 8u) ++st.gray;
    if (mx <= 48) ++st.dark;
    if (mn >= 240)
        ++st.white;
    else if (mx <= 15)
        ++st.black;
    else
        ++st.mid;
}

// Binary white-with-black-cutout visibility/alpha-mask detector (e.g. outfit/form cutout masks).
// Requires opaque grayscale pixels, majority white (>=50%), genuine black cutouts (>=0.1%),
// and sharp binary transitions (<=6% mid-gray anti-aliased edge pixels).
inline bool IsBinaryCutoutMask(const CutoutMaskStats& st) noexcept
{
    if (st.total == 0) return false;
    const double inv = 1.0 / static_cast<double>(st.total);
    const double opaque_frac = static_cast<double>(st.opaque) * inv;
    const double gray_frac = static_cast<double>(st.gray) * inv;
    const double white_frac = static_cast<double>(st.white) * inv;
    const double black_frac = static_cast<double>(st.black) * inv;
    const double mid_frac = static_cast<double>(st.mid) * inv;
    return opaque_frac >= 0.98 && gray_frac >= 0.98 &&
        white_frac >= 0.50 && black_frac >= 0.001 && mid_frac <= 0.06;
}

// Low-mip (64x64 / 128x128) resident streaming-tail cutout mask detector.
// Accounts for linear-space mip downsampling into sRGB (where 1-2% white bleed raises dark
// cutout interior texels into 16..48 and widens anti-aliased edge bands proportionally).
inline bool IsBinaryCutoutMaskLowMip(const CutoutMaskStats& st) noexcept
{
    if (st.total == 0) return false;
    const double inv = 1.0 / static_cast<double>(st.total);
    const double opaque_frac = static_cast<double>(st.opaque) * inv;
    const double gray_frac = static_cast<double>(st.gray) * inv;
    const double white_frac = static_cast<double>(st.white) * inv;
    const double black_frac = static_cast<double>(st.black) * inv;
    const double dark_frac = static_cast<double>(st.dark) * inv;
    const double mid_frac = static_cast<double>(st.mid) * inv;
    return opaque_frac >= 0.98 && gray_frac >= 0.98 &&
        white_frac >= 0.50 && mid_frac <= 0.12 &&
        (black_frac >= 0.001 || (white_frac >= 0.80 && dark_frac >= 0.001));
}

// Order-independent mip-chain equivalence DAG mapping streaming sub-mip hashes (e.g. 256/512/1024px)
// to their highest-resolution canonical mip0 root hash. Multi-hop edges (e.g. 512->2048, 512->1024,
// 1024->2048) resolve identically regardless of arrival or disk-load order, while any sub-mip whose
// observed parents reach >=2 unrelated roots (or overflow kMaxParents) resolves to 0 (ambiguous).
class VisualMipParentTable {
public:
    static constexpr uint32_t kAmbiguous = 0xFFFFFFFFu;
    static constexpr size_t   kMaxEntries = 32768;

    uint32_t Resolve(uint32_t hash) const noexcept
    {
        if (!hash || hash == kAmbiguous || map_.empty()) return 0;
        const uint32_t root = ResolveRoot(hash);
        return (root && root != kAmbiguous && root != hash) ? root : 0;
    }

    bool Note(uint32_t child, uint32_t parent)
    {
        if (!child || !parent || child == parent || child == kAmbiguous || parent == kAmbiguous) return false;
        if (CanReach(parent, child, true)) return false; // strict cycle guard
        auto it = map_.find(child);
        if (it == map_.end()) {
            if (map_.size() >= kMaxEntries) return false;
            Node n{};
            n.parents[0] = parent;
            n.count = 1;
            map_.emplace(child, n);
            return true;
        }
        Node& n = it->second;
        if (n.overflow) return false;
        for (uint8_t i = 0; i < n.count; ++i) {
            if (n.parents[i] == parent) return false;
        }
        // If an existing parent already lies above `parent` (e.g. child->2048 and 1024->2048 are
        // already known when child->1024 arrives), `parent` is strictly redundant.
        for (uint8_t i = 0; i < n.count; ++i) {
            if (CanReach(parent, n.parents[i], false)) return false;
        }
        // Drop any existing parent that `parent` already supersedes (e.g. child->1024 superseded
        // by child->2048 when 1024->2048 is known) to keep each node compact.
        uint8_t kept = 0;
        for (uint8_t i = 0; i < n.count; ++i) {
            if (!CanReach(n.parents[i], parent, false)) n.parents[kept++] = n.parents[i];
        }
        n.count = kept;
        if (n.count < Node::kMaxParents) {
            n.parents[n.count++] = parent;
            return true;
        }
        n.count = 0;
        n.overflow = true;
        return true;
    }

    // Export canonical (child, root) pairs for disk persistence, pruning stale intermediate hops
    // once a higher root satisfies `keep_parent`, and dropping edges that became ambiguous.
    template <class ParentPred>
    std::vector<std::pair<uint32_t, uint32_t>> CollectForParents(
        ParentPred keep_parent,
        const std::vector<std::pair<uint32_t, uint32_t>>& prev_persisted = {}) const
    {
        std::vector<std::pair<uint32_t, uint32_t>> out;
        for (const auto& kv : map_) {
            const uint32_t root = Resolve(kv.first);
            if (root && keep_parent(root)) out.emplace_back(kv.first, root);
        }
        for (const auto& mp : prev_persisted) {
            const uint32_t child = mp.first;
            const uint32_t prev_parent = mp.second;
            if (!child || !prev_parent || child == prev_parent || !keep_parent(prev_parent)) continue;
            const uint32_t root = Resolve(child);
            if (!root || keep_parent(root)) continue;
            if (root == prev_parent || CanReach(prev_parent, root, false))
                out.emplace_back(child, prev_parent);
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }

private:
    struct Node {
        static constexpr uint8_t kMaxParents = 8;
        std::array<uint32_t, kMaxParents> parents{};
        uint8_t count = 0;
        bool    overflow = false;
    };

    static constexpr int    kMaxHops = 8;
    static constexpr size_t kMaxVisit = 32;

    bool CanReach(uint32_t from, uint32_t target, bool on_overflow) const noexcept
    {
        if (from == target) return true;
        std::array<uint32_t, kMaxVisit> queue{};
        size_t head = 0, tail = 0;
        queue[tail++] = from;
        while (head < tail) {
            const uint32_t u = queue[head++];
            auto it = map_.find(u);
            if (it == map_.end()) continue;
            const Node& n = it->second;
            if (n.overflow) continue;
            for (uint8_t i = 0; i < n.count; ++i) {
                const uint32_t p = n.parents[i];
                if (p == target) return true;
                bool seen = false;
                for (size_t k = 0; k < tail; ++k) {
                    if (queue[k] == p) {
                        seen = true;
                        break;
                    }
                }
                if (!seen) {
                    if (tail >= kMaxVisit) return on_overflow;
                    queue[tail++] = p;
                }
            }
        }
        return false;
    }

    uint32_t ResolveRoot(uint32_t start) const noexcept
    {
        if (!start || start == kAmbiguous) return kAmbiguous;
        auto sit = map_.find(start);
        if (sit == map_.end()) return start;
        if (!sit->second.overflow && sit->second.count == 1) {
            uint32_t cur = sit->second.parents[0];
            for (int hop = 0; hop < kMaxHops; ++hop) {
                auto it = map_.find(cur);
                if (it == map_.end()) return cur;
                if (it->second.overflow || it->second.count == 0) return kAmbiguous;
                if (it->second.count != 1) break;
                const uint32_t next = it->second.parents[0];
                if (!next || next == cur || next == start) return kAmbiguous;
                cur = next;
            }
        }
        std::array<uint32_t, kMaxVisit> queue{};
        size_t head = 0, tail = 0;
        queue[tail++] = start;
        uint32_t common_root = 0;
        while (head < tail) {
            const uint32_t u = queue[head++];
            auto it = map_.find(u);
            if (it == map_.end()) {
                if (!common_root) common_root = u;
                else if (common_root != u) return kAmbiguous;
                continue;
            }
            const Node& n = it->second;
            if (n.overflow || n.count == 0) return kAmbiguous;
            for (uint8_t i = 0; i < n.count; ++i) {
                const uint32_t p = n.parents[i];
                if (!p || p == kAmbiguous || p == start) return kAmbiguous;
                bool seen = false;
                for (size_t k = 0; k < tail; ++k) {
                    if (queue[k] == p) {
                        seen = true;
                        break;
                    }
                }
                if (!seen) {
                    if (tail >= kMaxVisit) return kAmbiguous;
                    queue[tail++] = p;
                }
            }
        }
        return common_root ? common_root : kAmbiguous;
    }

    std::unordered_map<uint32_t, Node> map_;
};

// Pure opaque white neutralizer DDS detector (e.g. mod-supplied white mask clear texture).
inline bool IsPureWhiteNeutralizer(const CutoutMaskStats& st) noexcept
{
    if (st.total == 0) return false;
    const double inv = 1.0 / static_cast<double>(st.total);
    const double opaque_frac = static_cast<double>(st.opaque) * inv;
    const double gray_frac = static_cast<double>(st.gray) * inv;
    const double white_frac = static_cast<double>(st.white) * inv;
    const double mid_frac = static_cast<double>(st.mid) * inv;
    return opaque_frac >= 0.998 && gray_frac >= 0.998 &&
        white_frac >= 0.998 && st.black == 0 && mid_frac <= 0.002;
}

// Mix the pixel shader's declared SRV register mask into the program hash so passes sharing the
// same VS hash but using different PS SRV layouts (e.g. decl=0x1 t0=diffuse vs decl=0x3 t0=mask,
// t1=diffuse) never collide in proven-slot or disk-slot anti-flicker caches.
inline uint64_t ComputeSlotShaderKey(uint64_t prog_hash, uint64_t ps_decl_mask, bool ps_decl_known) noexcept
{
    if (!prog_hash) return 0;
    if (!ps_decl_known) return prog_hash;
    uint64_t h = prog_hash ^ 0x9e3779b97f4a7c15ull;
    h ^= ps_decl_mask;
    h *= 0x100000001b3ull;
    return h ? h : 1ull;
}

} // namespace wwmi_struct_tex
