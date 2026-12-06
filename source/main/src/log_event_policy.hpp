// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

namespace logger {

enum class EventPriority : uint8_t {
    Normal = 0,
    Critical = 1,
};

constexpr uint32_t kDefaultMinimalLogLineCap = 2000u;

struct MinimalLogBudget {
    uint32_t lines_written = 0;
    bool     cap_notice_emitted = false;

    bool ShouldEmit(bool debug_enabled, EventPriority prio, uint32_t cap, bool* emit_cap_notice = nullptr) noexcept
    {
        if (emit_cap_notice) *emit_cap_notice = false;
        if (debug_enabled || prio == EventPriority::Critical) return true;
        if (lines_written < cap) {
            ++lines_written;
            return true;
        }
        if (!cap_notice_emitted) {
            cap_notice_emitted = true;
            if (emit_cap_notice) *emit_cap_notice = true;
        }
        return false;
    }
};

namespace detail {

inline char FoldPathChar(char c) noexcept
{
    if (c == '/') return '\\';
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

inline std::string ReplaceCaseInsensitivePath(std::string_view input, std::string_view needle, std::string_view repl)
{
    if (needle.empty() || input.size() < needle.size()) return std::string(input);
    std::string out;
    out.reserve(input.size());
    size_t i = 0;
    while (i < input.size()) {
        bool match = (i + needle.size() <= input.size());
        if (match) {
            for (size_t k = 0; k < needle.size(); ++k) {
                if (FoldPathChar(input[i + k]) != FoldPathChar(needle[k])) {
                    match = false;
                    break;
                }
            }
        }
        if (match) {
            // Require path boundary after match so "\home\al" doesn't corrupt "\home\alice2".
            const size_t after = i + needle.size();
            const bool   at_boundary = (after == input.size()) ||
                input[after] == '\\' || input[after] == '/' ||
                input[after] == '\'' || input[after] == '"' ||
                input[after] == ' ' || input[after] == ':' || input[after] == ')' || input[after] == ']';
            if (at_boundary) {
                out.append(repl.data(), repl.size());
                i = after;
                continue;
            }
        }
        out.push_back(input[i++]);
    }
    return out;
}

inline std::string RedactHomePrefixSegments(std::string_view input)
{
    std::string out;
    out.reserve(input.size());
    auto match_ci = [&](size_t pos, std::string_view lit) {
        if (pos + lit.size() > input.size()) return false;
        for (size_t k = 0; k < lit.size(); ++k) {
            if (FoldPathChar(input[pos + k]) != FoldPathChar(lit[k])) return false;
        }
        return true;
    };

    size_t i = 0;
    while (i < input.size()) {
        // Match "<drive>:\Users\<name>", "<drive>:\home\<name>", or "/home/<name>".
        size_t prefix_len = 0;
        if (i + 2 < input.size() && std::isalpha(static_cast<unsigned char>(input[i])) && input[i + 1] == ':') {
            if (match_ci(i + 2, "\\users\\")) prefix_len = 9;
            else if (match_ci(i + 2, "\\home\\")) prefix_len = 8;
        } else if (match_ci(i, "/home/")) {
            prefix_len = 6;
        }
        if (prefix_len > 0) {
            size_t j = i + prefix_len;
            while (j < input.size() && input[j] != '\\' && input[j] != '/' &&
                   input[j] != '\'' && input[j] != '"' && input[j] != ' ' &&
                   input[j] != ')' && input[j] != ']' && input[j] != ',') {
                ++j;
            }
            if (j > i + prefix_len) {
                out.append("<USER>");
                i = j;
                continue;
            }
        }
        out.push_back(input[i++]);
    }
    return out;
}

} // namespace detail

// Replaces explicit USERPROFILE / HOME prefixes and generic <drive>:\Users\<name>,
// <drive>:\home\<name>, and /home/<name> segments with "<USER>".
inline std::string RedactUserPath(
    std::string_view text,
    std::string_view user_profile = {},
    std::string_view linux_home = {})
{
    auto trim_slash = [](std::string_view s) {
        while (!s.empty() && (s.back() == '\\' || s.back() == '/')) s.remove_suffix(1);
        return s;
    };
    std::string cur(text);
    const std::string_view up = trim_slash(user_profile);
    const std::string_view lh = trim_slash(linux_home);
    if (!up.empty()) cur = detail::ReplaceCaseInsensitivePath(cur, up, "<USER>");
    if (!lh.empty()) {
        if (lh.front() == '/') {
            std::string wine_home = "Z:" + std::string(lh);
            cur = detail::ReplaceCaseInsensitivePath(cur, wine_home, "<USER>");
        }
        cur = detail::ReplaceCaseInsensitivePath(cur, lh, "<USER>");
    }
    cur = detail::RedactHomePrefixSegments(cur);
    return cur;
}

} // namespace logger
