#pragma once

#include <string>

// ChromeDiscordRpc.log next to the dll. utf-8, thread safe, has levels, rotates at 1mb.
// file gets opened on the first write, NOT in DllMain (loader lock)
namespace dldt::log
{
    enum class Level : int
    {
        Debug = 0,
        Info = 1,
        Warn = 2,
        Error = 3,
        Off = 4,
    };

    void SetLevel(Level level);
    bool ParseLevel(const std::wstring& text, Level& out);
    const wchar_t* LevelName(Level level);

    void Write(Level level, const std::wstring& message);
    void Shutdown();

    inline void Debug(const std::wstring& message) { Write(Level::Debug, message); }
    inline void Info(const std::wstring& message) { Write(Level::Info, message); }
    inline void Warn(const std::wstring& message) { Write(Level::Warn, message); }
    inline void Error(const std::wstring& message) { Write(Level::Error, message); }
}
