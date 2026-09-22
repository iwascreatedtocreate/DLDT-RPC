//   dllmain.cpp      entry point + exports
//   Plugin.*         plugin object / vtable we hand to the editor
//   RpcService.*     background thread (ini reload, polling, sending presence)
//   EditorMonitor.*  window title + running processes
//   DiscordIpc.*     discord pipe protocol
//   Config.*         DiscordPresence.ini + watching it for changes
//   Log.*            utf-8 log with levels and rotation
//   Util.*           string / path helpers

#include "Log.h"
#include "Plugin.h"
#include "RpcService.h"

#include <windows.h>
#include <cstdint>

extern "C" __declspec(dllexport) void ChromeDiscordRpc_UpdateNow()
{
    dldt::rpc::RequestUpdate();
}

extern "C" __declspec(dllexport) void ChromeDiscordRpc_StopNow()
{
    dldt::rpc::Stop(5000);
}

extern "C" __declspec(dllexport) void* __fastcall InitializeMe(uintptr_t editor, uint32_t pluginIndex, uintptr_t pluginInterface, uintptr_t, int64_t)
{
    return dldt::plugin::Initialize(editor, pluginIndex, pluginInterface);
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved)
{
    switch (reason)
    {
    case DLL_PROCESS_ATTACH:
        // loader lock is held, no file io or threads in here (the log used to be opened here)
        DisableThreadLibraryCalls(module);
        dldt::plugin::BuildVtable();
        break;
    case DLL_PROCESS_DETACH:
        // reserved != nullptr means the process is exiting and the other threads are already dead, touch nothing.
        // otherwise we're being FreeLibrary'd, which can only happen after the rpc thread let go of
        // its ref (see RpcService.cpp), so closing the log is fine
        if (!reserved)
            dldt::log::Shutdown();
        break;
    default:
        break;
    }
    return TRUE;
}
