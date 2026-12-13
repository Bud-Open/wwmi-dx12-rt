// SPDX-License-Identifier: GPL-3.0-only
#include "log_event_policy.hpp"
#include <cassert>
#include <cstdio>
#include <string>

int main()
{
    using namespace logger;

    // 1. Minimal log budget: A2=OFF caps Normal events at `cap`, emits cap notice exactly once,
    //    and continues allowing Critical events; A2=ON (debug_enabled=true) never caps.
    {
        MinimalLogBudget b;
        bool             notice = false;
        assert(b.ShouldEmit(false, EventPriority::Normal, 2, &notice) && !notice);
        assert(b.ShouldEmit(false, EventPriority::Normal, 2, &notice) && !notice);
        // 3rd normal event hits cap and raises one-shot cap notice.
        assert(!b.ShouldEmit(false, EventPriority::Normal, 2, &notice) && notice);
        // 4th normal event stays dropped without re-emitting notice.
        assert(!b.ShouldEmit(false, EventPriority::Normal, 2, &notice) && !notice);
        // Critical events (FAULT / HOTKEY / RELOAD) still pass after cap.
        assert(b.ShouldEmit(false, EventPriority::Critical, 2, &notice) && !notice);
        // Raising debug level (A2=ON) removes the minimal cap immediately.
        assert(b.ShouldEmit(true, EventPriority::Normal, 2, &notice) && !notice);
    }

    // 2. Path redaction for Windows USERPROFILE, Linux HOME, Wine Z:\home\<user>, and generic fallbacks.
    {
        const std::string win = RedactUserPath(
            "failed to load C:\\Users\\TestUser\\AppData\\Local\\Mods\\foo.dds",
            "C:\\Users\\TestUser", "");
        assert(win == "failed to load <USER>\\AppData\\Local\\Mods\\foo.dds");

        const std::string wine = RedactUserPath(
            "migoto: Z:\\home\\alice\\wwmi-tree\\Mods\\Test\\Shader.hlsl: error",
            "C:\\users\\steamuser", "/home/alice");
        assert(wine == "migoto: <USER>\\wwmi-tree\\Mods\\Test\\Shader.hlsl: error");

        const std::string linux_p = RedactUserPath(
            "reading /home/bob/Games/WWMI/d3dx.ini",
            "", "/home/bob");
        assert(linux_p == "reading <USER>/Games/WWMI/d3dx.ini");

        // Generic fallback even when env vars are empty.
        const std::string fallback = RedactUserPath(
            "path='D:\\Users\\Player1\\Mods\\a.ini' and 'Z:\\home\\devuser\\b.hlsl'",
            "", "");
        assert(fallback == "path='<USER>\\Mods\\a.ini' and '<USER>\\b.hlsl'");

        // Boundary check: prefix without path separator must not corrupt longer sibling usernames.
        const std::string boundary = RedactUserPath(
            "C:\\Users\\al2\\Mods\\x.dds",
            "C:\\Users\\al", "");
        assert(boundary == "<USER>\\Mods\\x.dds"); // generic segment redacts whole username cleanly

        // Non-user paths stay untouched.
        const std::string game = RedactUserPath(
            "G:\\SteamLibrary\\steamapps\\common\\Wuthering Waves\\Client.exe",
            "C:\\Users\\TestUser", "");
        assert(game == "G:\\SteamLibrary\\steamapps\\common\\Wuthering Waves\\Client.exe");
    }

    std::puts("test_minimal_session_log: OK");
    return 0;
}
