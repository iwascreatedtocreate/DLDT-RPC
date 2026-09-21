#pragma once

#include <windows.h>

// background thread that watches the editor and talks to discord.
// fixed the races here: pipe, config and editor state all live on that one thread now,
// the functions below just signal it so theyre safe to call from any thread
namespace dldt::rpc
{
    bool Start();
    void Stop(DWORD timeoutMs);

    // reload ini + resend (starts the thread if needed). async now, it used to do
    // everything on the callers thread and that was the race
    void RequestUpdate();
}
