#pragma once

#include <windows.h>
#include <string>
#include <vector>

namespace dldt
{
    enum class EditorPhase
    {
        Waiting,  // editor window not there yet
        MainMenu, // editor open, no map
        Editing,  // map open
    };

    struct EditorStatus
    {
        EditorPhase phase = EditorPhase::Waiting;
        std::wstring target;         // map name/path, only when Editing
        bool compileWindow = false;  // "compile map" window is up
    };

    struct ProcessFlags
    {
        bool compiler = false;
        bool player = false;
    };

    // reads the editor windows. we run inside the editor process so these are all "our" windows
    class EditorMonitor
    {
    public:
        EditorStatus Inspect(bool fileNameOnly);

        // stays true for 15s after the last compile signal, otherwise the presence flickers
        // between compiling/editing every time the compiler restarts
        bool UpdateCompiling(bool signal);

    private:
        std::wstring m_cachedTarget;
        ULONGLONG m_lastCompileTick = 0;
    };

    // one snapshot for both lists (used to take two every tick). names must be lowercase
    ProcessFlags ScanProcesses(const std::vector<std::wstring>& compilerNames, const std::vector<std::wstring>& playerNames);
}
