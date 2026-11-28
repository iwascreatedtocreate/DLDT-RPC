<picture>
  <source media="(prefers-color-scheme: dark)" srcset="https://github.com/user-attachments/assets/7ff167e2-ed26-48b0-b39f-4ada79f23fba" />
  <source media="(prefers-color-scheme: light)" srcset="https://github.com/user-attachments/assets/e10bbed3-644c-4652-9a00-b6b121aac94d">
  <img alt="" src="" width="auto">
</picture>

<p align="center">Lightweight Discord RPC for Dying Light Developer Tools. Shows active map/file details on discord profile.</p>

## Install
1. Download `DiscordPresence.dll` from the [Releases](../../releases) page (or build it, see below).
2. Copy it to your `Dying Light Developer Tools\Plugins_x64_rwdi` directory.
3. Run the developer tools. The plugin loads automatically and creates `DiscordPresence.ini` next to the DLL.

No Visual C++ Redistributable is needed.

## Settings (`DiscordPresence.ini`)
The file is UTF-8, so any language works. **Changes are applied while the editor is running**, no restart needed.

| Key | Default | Meaning |
|---|---|---|
| `Enabled` | `1` | `0` hides the presence (it is cleared from Discord immediately) |
| `ClientId` | `1518223979880382618` | Discord application that owns the images |
| `PollMilliseconds` | `5000` | How often the editor is checked (1000 - 60000) |
| `LargeImage` / `LargeText` | `logo` / `Dying Light Developer Tools` | Big image and its hover text |
| `SmallImage` / `SmallText` | `ineditor` / `In Editor` | Small image while editing |
| `CompilingImage` / `CompilingText` | `ineditor` / `Compiling...` | Small image while compiling |
| `InGameImage` / `InGameText` | `playing` / `In Game` | Small image while the game player runs |
| `StateEditing`, `StateIdle`, `StateCompiling`, `StateInGame` | | Second line of the presence |
| `WaitingDetails`, `MainMenuDetails` | | First line before the editor is ready / with no map open |
| `FileNameOnly` | `1` | `0` shows the full map path (your user folder is shown as `~`) |
| `DetectCompiler`, `DetectPlayer` | `1` | Detect compilers / the game player |
| `CompilerProcesses`, `PlayerProcesses` | | Process names, separated by `;` |
| `VerifyDiscordProcess` | `1` | Only talk to a Discord pipe owned by one of `DiscordProcesses` |
| `DiscordProcesses` | `Discord.exe;DiscordPTB.exe;DiscordCanary.exe;DiscordDevelopment.exe;Vesktop.exe` | Trusted Discord clients |
| `LogLevel` | `Info` | `Debug`, `Info`, `Warn`, `Error` or `Off` |

Texts longer than 128 bytes are shortened (Discord's limit).
Problems are written to `ChromeDiscordRpc.log` next to the DLL (rotated at 1 MB). If Discord rejects something, for example an invalid `ClientId` or image key, the reason is in the log.

## Exports
| Function | Description |
|---|---|
| `ChromeDiscordRpc_UpdateNow()` | Re-read the INI and resend the presence (asynchronous) |
| `ChromeDiscordRpc_StopNow()` | Clear the presence and stop the background thread |

## Building
Open `ChromeDiscordRpc.sln` in Visual Studio 18 (2026) with the **Desktop development with C++** workload (MSVC v145 and Windows SDK 10.0.26100.0), choose `Release | x64` and build. Output: `x64\Release\DiscordPresence.dll`.

From a terminal:
```powershell
msbuild ChromeDiscordRpc.sln /m /p:Configuration=Release /p:Platform=x64
```

Every push is built by GitHub Actions. Pushing a tag such as `2.1` (it must match `DLDT_VERSION_STRING` in `src/Version.h`) publishes a release with the DLL attached.

### Source layout
| File | Responsibility |
|---|---|
| `src/dllmain.cpp` | DLL entry point and exports |
| `src/Plugin.*` | Plugin object / vtable handed to the editor |
| `src/RpcService.*` | Background thread: config reload, polling, presence updates |
| `src/EditorMonitor.*` | Reads the editor window title and running processes |
| `src/DiscordIpc.*` | Discord IPC protocol (handshake, READY, PING/PONG, errors, reconnect) |
| `src/Config.*` | INI parsing (UTF-8 / UTF-16 / ANSI), defaults and change watching |
| `src/Log.*` | UTF-8 log with levels and rotation |
| `src/Util.*` | String and path helpers |
| `src/Version.*` | Version number and Windows version resource |

<hr>

This project is licensed under the MIT License - see the [LICENSE](LICENSE) file for details.
