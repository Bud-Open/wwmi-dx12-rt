// SPDX-License-Identifier: GPL-3.0-only
// Structural DXIL IR decensor helpers for RabbitFX / non-RT character shaders.
//
// Wuthering Waves character pixel shaders combine up to three independent masks
// into a single FMin(...) - 1/3 opacity-mask test:
//   1. Screen-space 2-plane split/wipe (UI / transition cutouts)
//   2. 3x3 screen-space Bayer dither (@DITHER_THRESHOLDS_GLOBAL, [9 x float]),
//      which merges two branches before dithering:
//        - Branch B1 (3D camera-proximity occlusion volume, smoothstep * 54.5 + 0.5):
//          produces a per-pixel bypass factor `[ %b1_bypass, %b1_bb ]`
//        - Branch B2 (dual material opacity scalars):
//          computes `FMin(%scalarA, %scalarB)` from two Material cbuffer scalars
//   3. Texture/noise dissolve chain (character entry afterimage, teleport fade)
//
// Neutralizing Branch B1's bypass edge (`1.000000e+00`) and the camera-fade
// scalar inside Branch B2's `FMin(%scalarA, %scalarB)` removes close-camera
// dither transparency while preserving character animation opacity fades,
// dissolve effects, and screen-space wipes.

#pragma once

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_set>

namespace wwmi::rfx_decensor {

// The native path scans drawable GBuffer PSOs and color PSOs with the existing
// skeletal-palette proof. The shader must still prove a Bayer camera-fade chain.
constexpr bool NativeCameraFadeCandidate(bool vertex_and_pixel, unsigned color_targets,
    bool has_depth, bool skeletal_palette) noexcept
{
    return vertex_and_pixel && has_depth && color_targets != 0 &&
        (color_targets >= 4 || skeletal_palette);
}

struct BayerDitherPatchResult {
    unsigned camera_volume_neutralized = 0;
    unsigned camera_scalar_neutralized = 0;

    unsigned total() const noexcept { return camera_volume_neutralized + camera_scalar_neutralized; }
};

namespace detail {

inline bool IsSsaIdentChar(char c) noexcept
{
    const unsigned char uc = static_cast<unsigned char>(c);
    return std::isalnum(uc) != 0 || c == '_' || c == '.';
}

inline size_t FindSsaToken(const std::string& text, const std::string& token, size_t start = 0) noexcept
{
    if (token.empty()) return std::string::npos;
    for (size_t p = start; (p = text.find(token, p)) != std::string::npos; p += token.size()) {
        if (p > 0 && IsSsaIdentChar(text[p - 1])) continue;
        const size_t end = p + token.size();
        if (end < text.size() && IsSsaIdentChar(text[end])) continue;
        return p;
    }
    return std::string::npos;
}

inline std::string TrimLine(const std::string& raw)
{
    size_t b = 0;
    size_t e = raw.size();
    while (e > b && (raw[e - 1] == '\r' || raw[e - 1] == ' ' || raw[e - 1] == '\t')) --e;
    while (b < e && (raw[b] == ' ' || raw[b] == '\t')) ++b;
    return raw.substr(b, e - b);
}

inline std::string StripComment(const std::string& line)
{
    const size_t semi = line.find(';');
    const std::string s = (semi == std::string::npos) ? line : line.substr(0, semi);
    return TrimLine(s);
}

inline bool ParseSsaDef(const std::string& trimmed, std::string& lhs, std::string& rhs)
{
    if (trimmed.empty() || trimmed[0] != '%') return false;
    const size_t eq = trimmed.find(" = ");
    if (eq == std::string::npos || eq <= 1) return false;
    for (size_t i = 1; i < eq; ++i) {
        if (!IsSsaIdentChar(trimmed[i])) return false;
    }
    lhs = trimmed.substr(0, eq);
    rhs = trimmed.substr(eq + 3);
    return true;
}

inline bool ParseLlvmFloatLiteral(const std::string& tok, double& out) noexcept
{
    if (tok.size() == 18 && tok.rfind("0x", 0) == 0) {
        char* end = nullptr;
        const unsigned long long bits = std::strtoull(tok.c_str() + 2, &end, 16);
        if (end != tok.c_str() + tok.size()) return false;
        static_assert(sizeof(double) == sizeof(unsigned long long));
        std::memcpy(&out, &bits, sizeof out);
        return true;
    }
    char* end = nullptr;
    out = std::strtod(tok.c_str(), &end);
    return end != tok.c_str() && *end == '\0';
}

inline bool IsBlockTerminator(const std::string& trimmed) noexcept
{
    return trimmed.rfind("br ", 0) == 0 || trimmed.rfind("ret ", 0) == 0 ||
           trimmed == "ret void" || trimmed.rfind("switch ", 0) == 0 ||
           trimmed.rfind("unreachable", 0) == 0;
}

inline bool MatchBinaryF32Intrinsic(
    const std::string& rhs,
    const char* opcode_prefix,
    const std::string& expected_var,
    const char* expected_const) noexcept
{
    if (rhs.rfind(opcode_prefix, 0) != 0) return false;
    const size_t open = rhs.find('(');
    const size_t close = rhs.rfind(')');
    if (open == std::string::npos || close == std::string::npos || close <= open) return false;
    const std::string args = rhs.substr(open + 1, close - open - 1);

    const std::string a_first = ", float " + expected_var + ", float " + expected_const;
    const std::string b_first = ", float " + std::string(expected_const) + ", float " + expected_var;
    return args.find(a_first) != std::string::npos || args.find(b_first) != std::string::npos;
}

inline bool ParseFMinTwoSsaArgs(const std::string& rhs, std::string& arg_a, std::string& arg_b)
{
    static constexpr const char kPrefix[] = "call float @dx.op.binary.f32(i32 36, float ";
    if (rhs.rfind(kPrefix, 0) != 0) return false;
    const size_t a0 = std::strlen(kPrefix);
    const size_t comma = rhs.find(", float ", a0);
    if (comma == std::string::npos) return false;
    const size_t b0 = comma + 8;
    const size_t close = rhs.find(')', b0);
    if (close == std::string::npos) return false;
    arg_a = TrimLine(rhs.substr(a0, comma - a0));
    arg_b = TrimLine(rhs.substr(b0, close - b0));
    return !arg_a.empty() && arg_a[0] == '%' && !arg_b.empty() && arg_b[0] == '%';
}

inline bool LineEndOf(const std::string& s, size_t line_start, size_t& line_end, size_t& next_start) noexcept
{
    if (line_start >= s.size()) return false;
    const size_t nl = s.find('\n', line_start);
    if (nl == std::string::npos) {
        line_end = s.size();
        next_start = s.size();
    } else {
        line_end = nl;
        next_start = nl + 1;
    }
    return true;
}

inline bool ParseBinaryFloatOperands(const std::string& rhs, const char* op_prefix, std::string& a, std::string& b)
{
    if (rhs.rfind(op_prefix, 0) != 0) return false;
    const size_t float_pos = rhs.find("float ");
    if (float_pos == std::string::npos) return false;
    const size_t a_start = float_pos + 6;
    const size_t comma = rhs.find(", ", a_start);
    if (comma == std::string::npos) return false;
    a = TrimLine(rhs.substr(a_start, comma - a_start));
    const size_t b_start = comma + 2;
    const size_t trail = rhs.find(',', b_start);
    b = TrimLine((trail == std::string::npos) ? rhs.substr(b_start) : rhs.substr(b_start, trail - b_start));
    return !a.empty() && !b.empty();
}

inline bool FindSsaDefLine(const std::string& ir, const std::string& var, size_t& out_ls, size_t& out_le) noexcept
{
    const std::string key = "  " + var + " = ";
    size_t pos = 0;
    while ((pos = ir.find(key, pos)) != std::string::npos) {
        if (pos == 0 || ir[pos - 1] == '\n') {
            size_t next = 0;
            LineEndOf(ir, pos, out_le, next);
            out_ls = pos;
            return true;
        }
        pos += key.size();
    }
    return false;
}

// Neutralize the selected scalar operand (0 = first scalar sA, 1 = second scalar sB)
// of Branch B2's `FMin(%sA, %sB)` right before `byp_ls`.
inline bool NeutralizeBranchB2Scalar(
    std::string& ir,
    size_t byp_ls,
    size_t& search_pos,
    int target_operand_index)
{
    static constexpr const char kOneLit[] = "1.000000e+00";

    // Find the start of Branch B2's basic block (last `; <label>:` or `br label` before byp_ls).
    size_t block_end = byp_ls;
    // Skip back past the merge block label and fade phi to the `br label` ending Branch B2.
    const size_t br_pos = ir.rfind("\n  br label ", block_end);
    if (br_pos == std::string::npos) return false;
    const size_t b2_end = br_pos + 1;
    // Branch B2 begins at the preceding label or previous basic block terminator.
    const size_t label_pos = ir.rfind("\n; <label>:", b2_end);
    if (label_pos == std::string::npos || b2_end - label_pos > 4096) return false;
    const size_t b2_start = label_pos + 1;

    std::unordered_set<std::string> cb_extracts;
    size_t cur = b2_start;
    while (cur < b2_end) {
        size_t le = 0;
        size_t next = 0;
        if (!LineEndOf(ir, cur, le, next)) break;
        const std::string raw = ir.substr(cur, le - cur);
        const std::string trimmed = StripComment(raw);
        std::string lhs;
        std::string rhs;
        if (ParseSsaDef(trimmed, lhs, rhs)) {
            if (rhs.rfind("extractvalue %dx.types.CBufRet.f32 %", 0) == 0) {
                cb_extracts.insert(lhs);
            } else {
                std::string arg_a;
                std::string arg_b;
                if (ParseFMinTwoSsaArgs(rhs, arg_a, arg_b) &&
                    cb_extracts.count(arg_a) != 0 && cb_extracts.count(arg_b) != 0) {
                    const std::string& target = (target_operand_index == 0) ? arg_a : arg_b;
                    const std::string needle = (target_operand_index == 0)
                        ? ("i32 36, float " + target + ", float ")
                        : (", float " + target + ")");
                    const size_t hit = raw.find(needle);
                    if (hit == std::string::npos) return false;
                    const size_t var_off = (target_operand_index == 0) ? 14 : 8;
                    const size_t abs_pos = cur + hit + var_off;
                    const size_t old_len = target.size();
                    const size_t new_len = std::strlen(kOneLit);
                    ir.replace(abs_pos, old_len, kOneLit);
                    if (abs_pos < search_pos) {
                        search_pos = search_pos + new_len - old_len;
                    }
                    return true;
                }
            }
        }
        cur = next;
    }
    return false;
}

} // namespace detail

inline BayerDitherPatchResult NeutralizeBayerDitherOpacityMasks(std::string& ir, int b2_scalar_index = 0)
{
    using namespace detail;
    BayerDitherPatchResult result{};

    static constexpr const char kNineFloatGep[] = "[9 x float], [9 x float]* @";
    static constexpr const char kFMaxPrefix[] = "call float @dx.op.binary.f32(i32 35, ";
    static constexpr const char kFMinPrefix[] = "call float @dx.op.binary.f32(i32 36, ";
    static constexpr const char kOneLit[] = "1.000000e+00";
    static constexpr const char kZeroLit[] = "0.000000e+00";
    static constexpr const char kCamVolumeScale[] = "5.450000e+01";

    size_t search_pos = 0;
    while (search_pos < ir.size()) {
        const size_t gep_hit = ir.find(kNineFloatGep, search_pos);
        if (gep_hit == std::string::npos) break;

        const size_t prev_nl = ir.rfind('\n', gep_hit);
        const size_t gep_ls = (prev_nl == std::string::npos) ? 0 : prev_nl + 1;
        size_t gep_le = 0;
        size_t next_ls = 0;
        LineEndOf(ir, gep_ls, gep_le, next_ls);
        search_pos = next_ls;

        const std::string gep_trimmed = StripComment(ir.substr(gep_ls, gep_le - gep_ls));
        std::string gep_var;
        std::string gep_rhs;
        if (!ParseSsaDef(gep_trimmed, gep_var, gep_rhs)) continue;
        if (gep_rhs.rfind("getelementptr ", 0) != 0) continue;

        // Step 1: Confirm the 3x3 Bayer dither chain in the same basic block.
        std::string thr_var;
        std::string sub_var;
        std::string mx_var;
        std::string mn_var;
        std::string add_var;

        size_t cur_ls = next_ls;
        for (int step = 0; step < 24 && cur_ls < ir.size(); ++step) {
            size_t cur_le = 0;
            size_t cur_next = 0;
            if (!LineEndOf(ir, cur_ls, cur_le, cur_next)) break;
            const std::string trimmed = StripComment(ir.substr(cur_ls, cur_le - cur_ls));
            cur_ls = cur_next;

            if (trimmed.empty()) continue;
            if (IsBlockTerminator(trimmed)) break;

            std::string lhs;
            std::string rhs;
            if (!ParseSsaDef(trimmed, lhs, rhs)) continue;

            if (thr_var.empty()) {
                if (rhs.rfind("load float, float* ", 0) == 0 && FindSsaToken(rhs, gep_var, 19) == 19) {
                    thr_var = lhs;
                }
                continue;
            }
            if (sub_var.empty()) {
                std::string a;
                std::string b;
                if (ParseBinaryFloatOperands(rhs, "fsub ", a, b) && b == thr_var) {
                    sub_var = lhs;
                }
                continue;
            }
            if (mx_var.empty()) {
                if (MatchBinaryF32Intrinsic(rhs, kFMaxPrefix, sub_var, kZeroLit)) {
                    mx_var = lhs;
                }
                continue;
            }
            if (mn_var.empty()) {
                if (MatchBinaryF32Intrinsic(rhs, kFMinPrefix, mx_var, kOneLit)) {
                    mn_var = lhs;
                }
                continue;
            }
            if (add_var.empty()) {
                std::string a;
                std::string b;
                double bias_val = 0.0;
                if (ParseBinaryFloatOperands(rhs, "fadd ", a, b) && a == mn_var &&
                    ParseLlvmFloatLiteral(b, bias_val) && bias_val >= 0.30 && bias_val <= 0.35) {
                    add_var = lhs;
                    break;
                }
            }
        }

        if (add_var.empty()) continue;

        // Step 2: Follow the post-Bayer merge phi and lerp to locate the exact bypass SSA variable.
        std::string bphi_var;
        std::string inv_var;
        std::string bypass_var;

        size_t scan_ls = cur_ls;
        for (int step = 0; step < 32 && scan_ls < ir.size(); ++step) {
            size_t scan_le = 0;
            size_t scan_next = 0;
            if (!LineEndOf(ir, scan_ls, scan_le, scan_next)) break;
            const std::string trimmed = StripComment(ir.substr(scan_ls, scan_le - scan_ls));
            scan_ls = scan_next;

            if (trimmed.rfind("define ", 0) == 0 || trimmed == "}") break;

            std::string lhs;
            std::string rhs;
            if (!ParseSsaDef(trimmed, lhs, rhs)) continue;

            if (bphi_var.empty()) {
                const std::string add_edge = "[ " + add_var + ", %";
                const std::string one_edge = "[ 1.000000e+00, %";
                if (rhs.rfind("phi float ", 0) == 0 && rhs.find(add_edge) != std::string::npos &&
                    rhs.find(one_edge) != std::string::npos) {
                    bphi_var = lhs;
                }
                continue;
            }
            if (inv_var.empty()) {
                std::string a;
                std::string b;
                if (ParseBinaryFloatOperands(rhs, "fsub ", a, b) && a == kOneLit && b == bphi_var) {
                    inv_var = lhs;
                }
                continue;
            }
            std::string a;
            std::string b;
            if (ParseBinaryFloatOperands(rhs, "fmul ", a, b)) {
                if (a == inv_var && !b.empty() && b[0] == '%') {
                    bypass_var = b;
                    break;
                }
                if (b == inv_var && !a.empty() && a[0] == '%') {
                    bypass_var = a;
                    break;
                }
            }
        }

        if (bypass_var.empty()) continue;

        // Step 3: Verify %bypass is the B1/B2 merge phi backed by Branch B1 (`5.450000e+01`).
        size_t byp_ls = 0;
        size_t byp_le = 0;
        if (!FindSsaDefLine(ir, bypass_var, byp_ls, byp_le)) continue;
        const std::string byp_raw = ir.substr(byp_ls, byp_le - byp_ls);
        const std::string byp_trimmed = StripComment(byp_raw);
        std::string byp_lhs;
        std::string byp_rhs;
        if (!ParseSsaDef(byp_trimmed, byp_lhs, byp_rhs) || byp_rhs.rfind("phi float ", 0) != 0) continue;

        const std::string zero_edge = "[ 0.000000e+00, %";
        if (byp_raw.find(zero_edge) == std::string::npos) continue;

        const size_t ctx_start = (byp_ls > 8192) ? (byp_ls - 8192) : 0;
        if (ir.find(kCamVolumeScale, ctx_start) >= byp_ls) continue;

        // 3a. Neutralize Branch B1's bypass edge (`%b1_val` -> `1.000000e+00`).
        size_t bracket = 0;
        while ((bracket = byp_raw.find("[ %", bracket)) != std::string::npos) {
            const size_t val_start = bracket + 2;
            const size_t val_comma = byp_raw.find(", %", val_start);
            if (val_comma == std::string::npos) break;
            const std::string b1_val = byp_raw.substr(val_start, val_comma - val_start);
            bool valid_ssa = b1_val.size() >= 2 && b1_val[0] == '%';
            for (size_t i = 1; valid_ssa && i < b1_val.size(); ++i) {
                if (!IsSsaIdentChar(b1_val[i])) valid_ssa = false;
            }
            if (valid_ssa) {
                const size_t abs_pos = byp_ls + val_start;
                const size_t old_len = b1_val.size();
                const size_t new_len = std::strlen(kOneLit);
                ir.replace(abs_pos, old_len, kOneLit);
                if (abs_pos < search_pos) {
                    search_pos = search_pos + new_len - old_len;
                }
                ++result.camera_volume_neutralized;
                break;
            }
            bracket += 3;
        }

        // 3b. Neutralize the camera-fade scalar inside Branch B2's `FMin(%sA, %sB)`,
        // preserving the companion character-opacity scalar.
        if (b2_scalar_index == 0 || b2_scalar_index == 1) {
            // Re-locate byp_ls after possible edit above.
            size_t cur_byp_ls = 0;
            size_t cur_byp_le = 0;
            if (FindSsaDefLine(ir, bypass_var, cur_byp_ls, cur_byp_le) &&
                NeutralizeBranchB2Scalar(ir, cur_byp_ls, search_pos, b2_scalar_index)) {
                ++result.camera_scalar_neutralized;
            }
        }
    }

    return result;
}

} // namespace wwmi::rfx_decensor
