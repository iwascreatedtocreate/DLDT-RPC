#include "EditorMonitor.h"
#include "Util.h"

#include <tlhelp32.h>
#include <algorithm>
#include <iterator>

namespace dldt
{
    namespace
    {
        constexpr wchar_t kProductLower[] = L"dying light developer tools";
        constexpr wchar_t kDocumentMarkerLower[] = L" - dying light developer tools";
        constexpr DWORD kMessageTimeoutMs = 50;
        constexpr WPARAM kMaxTitleChars = 32767;
        constexpr ULONGLONG kCompileHoldMs = 15000;

        bool GetWindowTitle(HWND hwnd, std::wstring& out)
        {
            // SendMessageTimeout so we dont hang when the ui thread is busy.
            // also no more fixed 512 char buffer, long map paths broke the title parsing
            DWORD_PTR length = 0;
            if (!SendMessageTimeoutW(hwnd, WM_GETTEXTLENGTH, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, kMessageTimeoutMs, &length))
                return false;
            if (length == 0)
            {
                out.clear();
                return true;
            }
            length = (std::min)(static_cast<WPARAM>(length), kMaxTitleChars);
            std::wstring buffer(static_cast<size_t>(length) + 1, L'\0');
            DWORD_PTR copied = 0;
            if (!SendMessageTimeoutW(hwnd, WM_GETTEXT, static_cast<WPARAM>(buffer.size()), reinterpret_cast<LPARAM>(buffer.data()),
                    SMTO_ABORTIFHUNG | SMTO_BLOCK, kMessageTimeoutMs, &copied))
                return false;
            buffer.resize((std::min)(static_cast<size_t>(copied), buffer.size() - 1));
            out = std::move(buffer);
            return true;
        }

        std::wstring WindowClass(HWND hwnd)
        {
            wchar_t buffer[256]{};
            GetClassNameW(hwnd, buffer, static_cast<int>(std::size(buffer)));
            return ToLower(buffer);
        }

        struct WindowScan
        {
            DWORD pid = 0;
            std::wstring editorTitle;
            bool editorHasDocument = false;
            bool compileWindow = false;
        };

        BOOL CALLBACK ScanWindow(HWND hwnd, LPARAM param)
        {
            WindowScan* scan = reinterpret_cast<WindowScan*>(param);
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid != scan->pid || !IsWindowVisible(hwnd))
                return TRUE;

            std::wstring title;
            if (!GetWindowTitle(hwnd, title) || title.empty())
                return TRUE;
            std::wstring lower = ToLower(title);

            if (lower.find(L"compile map") != std::wstring::npos || lower.find(L"compiling map") != std::wstring::npos)
                scan->compileWindow = true;

            if (!scan->editorHasDocument && GetParent(hwnd) == nullptr && lower.find(kProductLower) != std::wstring::npos)
            {
                // mfc frame window. look here first if the editor ever stops using mfc
                std::wstring cls = WindowClass(hwnd);
                if (cls.rfind(L"afx", 0) == 0 || cls.find(L"wnd") != std::wstring::npos)
                {
                    scan->editorTitle = title;
                    scan->editorHasDocument = lower.find(kDocumentMarkerLower) != std::wstring::npos;
                }
            }
            return TRUE; // keep going, the compile window might be later in the list
        }

        bool Contains(const std::vector<std::wstring>& names, const std::wstring& value)
        {
            return std::find(names.begin(), names.end(), value) != names.end();
        }
    }

    EditorStatus EditorMonitor::Inspect(bool fileNameOnly)
    {
        WindowScan scan;
        scan.pid = GetCurrentProcessId();
        EnumWindows(ScanWindow, reinterpret_cast<LPARAM>(&scan));

        EditorStatus status;
        status.compileWindow = scan.compileWindow;

        if (scan.editorTitle.empty())
        {
            // window gone for a moment (busy / being recreated), keep showing the last map
            if (!m_cachedTarget.empty())
            {
                status.phase = EditorPhase::Editing;
                status.target = m_cachedTarget;
            }
            return status;
        }

        // fixed: this find used to be case sensitive while the window search wasnt.
        // index is fine on the original title since ToLower keeps the length
        size_t pos = ToLower(scan.editorTitle).find(kDocumentMarkerLower);
        std::wstring path = pos == std::wstring::npos ? L"" : Trim(scan.editorTitle.substr(0, pos));
        if (path.empty())
        {
            // fixed: closing a map used to keep returning the cached map forever, never showed main menu again
            m_cachedTarget.clear();
            status.phase = EditorPhase::MainMenu;
            return status;
        }

        status.phase = EditorPhase::Editing;
        status.target = fileNameOnly ? FileNameFromPath(path) : MaskUserProfile(path);
        m_cachedTarget = status.target;
        return status;
    }

    bool EditorMonitor::UpdateCompiling(bool signal)
    {
        ULONGLONG now = GetTickCount64();
        if (signal)
            m_lastCompileTick = now;
        return m_lastCompileTick != 0 && now - m_lastCompileTick < kCompileHoldMs;
    }

    ProcessFlags ScanProcesses(const std::vector<std::wstring>& compilerNames, const std::vector<std::wstring>& playerNames)
    {
        ProcessFlags flags;
        if (compilerNames.empty() && playerNames.empty())
            return flags;
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE)
            return flags;
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        if (Process32FirstW(snapshot, &entry))
        {
            do
            {
                std::wstring exe = ToLower(entry.szExeFile);
                flags.compiler = flags.compiler || Contains(compilerNames, exe);
                flags.player = flags.player || Contains(playerNames, exe);
            } while ((!flags.compiler || !flags.player) && Process32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
        return flags;
    }
}
