#include "Log.h"
#include "Util.h"

#include <windows.h>
#include <atomic>
#include <cstdio>

// fixed: the old version used std::wofstream which choked on turkish chars (ş, ğ, ı) in paths,
// the stream went into fail state and logging just silently stopped. we write utf-8 bytes ourselves now

namespace dldt::log
{
    namespace
    {
        constexpr ULONGLONG kMaxLogBytes = 1024 * 1024; // 1mb then rotate to .log.1, keeping one old file is enough

        SRWLOCK g_lock = SRWLOCK_INIT;
        HANDLE g_file = INVALID_HANDLE_VALUE;
        ULONGLONG g_size = 0;
        bool g_openFailed = false;
        std::atomic<int> g_level{ static_cast<int>(Level::Info) };

        std::wstring LogPath()
        {
            return ModuleDirectory() + L"\\ChromeDiscordRpc.log";
        }

        bool OpenLocked()
        {
            g_file = CreateFileW(LogPath().c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (g_file == INVALID_HANDLE_VALUE)
            {
                // dont retry on every write if the folder isnt writable (program files etc)
                // todo: fall back to %localappdata% at some point
                g_openFailed = true;
                return false;
            }
            LARGE_INTEGER size{};
            g_size = GetFileSizeEx(g_file, &size) ? static_cast<ULONGLONG>(size.QuadPart) : 0;
            return true;
        }

        void CloseLocked()
        {
            if (g_file != INVALID_HANDLE_VALUE)
            {
                CloseHandle(g_file);
                g_file = INVALID_HANDLE_VALUE;
            }
        }

        void RotateLocked()
        {
            CloseLocked();
            std::wstring path = LogPath();
            MoveFileExW(path.c_str(), (path + L".1").c_str(), MOVEFILE_REPLACE_EXISTING);
            OpenLocked();
        }

        std::wstring TimeStamp()
        {
            SYSTEMTIME st{};
            GetLocalTime(&st);
            wchar_t buffer[32]{};
            swprintf_s(buffer, L"%04u-%02u-%02u %02u:%02u:%02u.%03u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
            return buffer;
        }
    }

    void SetLevel(Level level)
    {
        g_level.store(static_cast<int>(level));
    }

    bool ParseLevel(const std::wstring& text, Level& out)
    {
        std::wstring value = ToLower(Trim(text));
        if (value == L"debug")
            out = Level::Debug;
        else if (value == L"info")
            out = Level::Info;
        else if (value == L"warn" || value == L"warning")
            out = Level::Warn;
        else if (value == L"error")
            out = Level::Error;
        else if (value == L"off" || value == L"none")
            out = Level::Off;
        else
            return false;
        return true;
    }

    const wchar_t* LevelName(Level level)
    {
        switch (level)
        {
        case Level::Debug:
            return L"DEBUG";
        case Level::Info:
            return L"INFO";
        case Level::Warn:
            return L"WARN";
        case Level::Error:
            return L"ERROR";
        default:
            return L"OFF";
        }
    }

    void Write(Level level, const std::wstring& message)
    {
        int current = g_level.load();
        if (current == static_cast<int>(Level::Off) || static_cast<int>(level) < current)
            return;

        std::wstring line = TimeStamp() + L" [" + LevelName(level) + L"] " + message + L"\r\n";
        OutputDebugStringW(line.c_str());
        std::string utf8 = WideToUtf8(line);

        AcquireSRWLockExclusive(&g_lock);
        if (g_file == INVALID_HANDLE_VALUE && !g_openFailed)
            OpenLocked();
        if (g_file != INVALID_HANDLE_VALUE && g_size + utf8.size() > kMaxLogBytes)
            RotateLocked();
        if (g_file != INVALID_HANDLE_VALUE)
        {
            DWORD written = 0;
            if (WriteFile(g_file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr))
                g_size += written;
        }
        ReleaseSRWLockExclusive(&g_lock);
    }

    void Shutdown()
    {
        AcquireSRWLockExclusive(&g_lock);
        CloseLocked();
        ReleaseSRWLockExclusive(&g_lock);
    }
}
