#include "RpcService.h"
#include "Config.h"
#include "DiscordIpc.h"
#include "EditorMonitor.h"
#include "Log.h"
#include "Util.h"
#include "Version.h"

#include <algorithm>
#include <ctime>
#include <exception>
#include <memory>
#include <mutex>
#include <new>

namespace dldt::rpc
{
    namespace
    {
        constexpr size_t kMaxTextBytes = 128;   // discord rejects the whole activity if a text is longer
        constexpr DWORD kReloadSettleMs = 300;  // give the text editor a moment to finish saving
        constexpr DWORD kStalledRestartWaitMs = 5000;

        struct Activity
        {
            std::string details;
            std::string state;
            std::string smallImage;
            std::string smallText;

            bool operator==(const Activity& other) const
            {
                return details == other.details && state == other.state && smallImage == other.smallImage && smallText == other.smallText;
            }
            bool operator!=(const Activity& other) const { return !(*this == other); }
        };

        Activity BuildActivity(const Config& config, EditorMonitor& monitor)
        {
            EditorStatus status = monitor.Inspect(config.fileNameOnly);

            Activity activity;
            switch (status.phase)
            {
            case EditorPhase::Waiting:
                activity.details = config.waitingDetails;
                activity.state = config.stateIdle;
                break;
            case EditorPhase::MainMenu:
                activity.details = config.mainMenuDetails;
                activity.state = config.stateIdle;
                break;
            case EditorPhase::Editing:
                activity.details = WideToUtf8(status.target);
                activity.state = config.stateEditing;
                break;
            }
            activity.smallImage = config.smallImage;
            activity.smallText = config.smallText;

            static const std::vector<std::wstring> kNone;
            ProcessFlags processes = ScanProcesses(config.detectCompiler ? config.compilerProcesses : kNone,
                config.detectPlayer ? config.playerProcesses : kNone);

            if (config.detectCompiler && monitor.UpdateCompiling(status.compileWindow || processes.compiler))
            {
                activity.state = config.stateCompiling;
                activity.smallImage = config.compilingImage;
                activity.smallText = config.compilingText;
            }
            else if (config.detectPlayer && processes.player)
            {
                activity.state = config.stateInGame;
                activity.smallImage = config.inGameImage;
                activity.smallText = config.inGameText;
            }
            return activity;
        }

        class JsonObject
        {
        public:
            // skip empty values, discord doesnt like empty strings
            void Text(const char* name, const std::string& value) { Raw(name, value.empty() ? std::string() : Quote(TruncateUtf8(value, kMaxTextBytes))); }
            void Key(const char* name, const std::string& value) { Raw(name, value.empty() ? std::string() : Quote(value)); }

            void Raw(const char* name, const std::string& json)
            {
                if (json.empty())
                    return;
                if (!m_body.empty())
                    m_body += ',';
                m_body += '"';
                m_body += name;
                m_body += "\":";
                m_body += json;
            }

            bool Empty() const { return m_body.empty(); }
            std::string Str() const { return "{" + m_body + "}"; }

        private:
            static std::string Quote(const std::string& value) { return "\"" + JsonEscape(value) + "\""; }
            std::string m_body;
        };

        std::string ActivityJson(const Activity& activity, const Config& config, long long startTime)
        {
            JsonObject assets;
            assets.Key("large_image", config.largeImage);
            assets.Text("large_text", config.largeText);
            assets.Key("small_image", activity.smallImage);
            assets.Text("small_text", activity.smallText);

            JsonObject timestamps;
            timestamps.Raw("start", std::to_string(startTime));

            JsonObject root;
            root.Text("details", activity.details);
            root.Text("state", activity.state);
            root.Raw("timestamps", timestamps.Str());
            if (!assets.Empty())
                root.Raw("assets", assets.Str());
            return root.Str();
        }

        class Service
        {
        public:
            Service(HANDLE stopEvent, HANDLE updateEvent) : m_stopEvent(stopEvent), m_updateEvent(updateEvent) {}
            void Run();

        private:
            void ApplyConfig(Config next);
            void Tick();
            bool Stopping(DWORD waitMs) const { return WaitForSingleObject(m_stopEvent, waitMs) == WAIT_OBJECT_0; }

            HANDLE m_stopEvent;
            HANDLE m_updateEvent;
            Config m_config;
            ConfigWatcher m_watcher;
            DiscordIpc m_ipc;
            EditorMonitor m_monitor;
            Activity m_lastSent;
            bool m_force = true;
            uint64_t m_lastGeneration = 0;
            long long m_startTime = 0;
            ULONGLONG m_nextTick = 0;
        };

        void Service::Run()
        {
            m_startTime = static_cast<long long>(time(nullptr));
            m_config = LoadConfig();
            log::SetLevel(m_config.logLevel);
            log::Info(L"DiscordPresence " + Utf8ToWide(DLDT_VERSION_STRING) + L" started; config: " + ConfigPath());
            if (!m_config.enabled)
                log::Info(L"Presence is disabled in the INI (Enabled=0); waiting for it to be enabled");
            m_ipc.Configure(m_config.clientId, m_config.verifyDiscordProcess, m_config.discordProcesses);
            if (!m_watcher.Start())
                log::Warn(L"Cannot watch the plugin folder for INI changes; it will be checked on every poll instead");

            for (;;)
            {
                HANDLE watchHandle = m_watcher.Handle();
                HANDLE handles[3] = { m_stopEvent, m_updateEvent, watchHandle };
                DWORD count = watchHandle ? 3 : 2;

                DWORD timeout = INFINITE;
                if (m_config.enabled)
                {
                    ULONGLONG now = GetTickCount64();
                    timeout = m_nextTick > now ? static_cast<DWORD>((std::min)(m_nextTick - now, 60000ULL)) : 0;
                }
                else if (!watchHandle)
                {
                    timeout = 5000; // no change notifications, just poll the ini
                }

                DWORD result = WaitForMultipleObjects(count, handles, FALSE, timeout);
                if (result == WAIT_OBJECT_0)
                    break;
                if (result == WAIT_FAILED)
                {
                    log::Error(L"WaitForMultipleObjects failed (error " + std::to_wstring(GetLastError()) + L")");
                    if (Stopping(1000))
                        break;
                    continue;
                }

                bool reload = false;
                if (result == WAIT_OBJECT_0 + 1)
                {
                    reload = true; // ChromeDiscordRpc_UpdateNow was called
                }
                else if (result == WAIT_OBJECT_0 + 2 || (result == WAIT_TIMEOUT && !watchHandle))
                {
                    if (m_watcher.CheckChanged())
                    {
                        if (Stopping(kReloadSettleMs))
                            break;
                        m_watcher.CheckChanged(); // eat the rest of the save notifications
                        log::Info(L"INI change detected");
                        reload = true;
                    }
                    else if (result != WAIT_TIMEOUT)
                    {
                        continue; // something else in the folder changed (probably our own log)
                    }
                }

                if (reload)
                    ApplyConfig(LoadConfig());
                if (m_config.enabled && GetTickCount64() >= m_nextTick)
                    Tick();
            }

            m_ipc.ClearActivity();
            m_ipc.Disconnect();
            m_watcher.Stop();
            log::Info(L"DiscordPresence stopped");
        }

        void Service::ApplyConfig(Config next)
        {
            log::SetLevel(next.logLevel);
            if (m_config.enabled && !next.enabled)
            {
                m_ipc.ClearActivity();
                m_ipc.Disconnect();
                log::Info(L"Presence disabled; cleared from Discord");
            }
            else if (!m_config.enabled && next.enabled)
            {
                log::Info(L"Presence enabled");
            }
            m_ipc.Configure(next.clientId, next.verifyDiscordProcess, next.discordProcesses);
            m_config = std::move(next);
            m_force = true;
            m_nextTick = 0;
            log::Info(L"Config applied");
        }

        // todo: discord rate limits SET_ACTIVITY (around 5 per 20s). we only send on change so its fine
        // for now, but look here if the presence ever starts lagging behind
        void Service::Tick()
        {
            m_nextTick = GetTickCount64() + m_config.pollMilliseconds;
            m_ipc.Pump();
            if (!m_ipc.EnsureConnected())
                return;
            if (m_ipc.Generation() != m_lastGeneration)
            {
                m_lastGeneration = m_ipc.Generation();
                m_force = true; // new connection, discord doesnt know our state yet
            }

            Activity activity = BuildActivity(m_config, m_monitor);
            if (!m_force && activity == m_lastSent)
                return;
            if (m_ipc.SetActivity(ActivityJson(activity, m_config, m_startTime)))
            {
                m_lastSent = activity;
                m_force = false;
                log::Info(L"Activity updated: " + Utf8ToWide(activity.details) + L" / " + Utf8ToWide(activity.state));
            }
        }

        // thread lifetime stuff

        struct ThreadContext
        {
            HMODULE pinnedModule;
            HANDLE stopEvent;
            HANDLE updateEvent;
        };

        std::mutex g_mutex;
        HANDLE g_thread = nullptr;
        HANDLE g_stopEvent = nullptr;
        HANDLE g_updateEvent = nullptr;

        DWORD WINAPI ThreadMain(void* param)
        {
            HMODULE module = static_cast<ThreadContext*>(param)->pinnedModule;
            {
                std::unique_ptr<ThreadContext> context(static_cast<ThreadContext*>(param));
                try
                {
                    Service service(context->stopEvent, context->updateEvent);
                    service.Run();
                }
                catch (const std::exception& e)
                {
                    log::Error(L"RPC thread stopped by an exception: " + Utf8ToWide(e.what()));
                }
                catch (...)
                {
                    log::Error(L"RPC thread stopped by an unknown exception");
                }
            }
            // fixed: the thread holds its own ref to the dll now, so FreeLibrary cant unload the code
            // out from under it anymore (that was a crash). this drops the ref and exits in one go
            FreeLibraryAndExitThread(module, 0);
        }

        void CloseHandlesLocked()
        {
            for (HANDLE* handle : { &g_thread, &g_stopEvent, &g_updateEvent })
            {
                if (*handle)
                {
                    CloseHandle(*handle);
                    *handle = nullptr;
                }
            }
        }

        bool StartLocked()
        {
            if (g_thread)
            {
                if (WaitForSingleObject(g_thread, 0) == WAIT_TIMEOUT)
                {
                    bool stopping = WaitForSingleObject(g_stopEvent, 0) == WAIT_OBJECT_0;
                    if (!stopping)
                        return true; // already running
                    // last Stop() timed out, give the old thread a bit more time
                    if (WaitForSingleObject(g_thread, kStalledRestartWaitMs) != WAIT_OBJECT_0)
                    {
                        log::Error(L"Previous RPC thread is still shutting down; cannot restart yet");
                        return false;
                    }
                }
                CloseHandlesLocked();
            }

            g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            g_updateEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!g_stopEvent || !g_updateEvent)
            {
                log::Error(L"Could not create the RPC thread events");
                CloseHandlesLocked();
                return false;
            }

            HMODULE pinned = nullptr;
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&ThreadMain), &pinned))
            {
                log::Error(L"Could not take a reference to the plugin DLL");
                CloseHandlesLocked();
                return false;
            }

            ThreadContext* context = new (std::nothrow) ThreadContext{ pinned, g_stopEvent, g_updateEvent };
            g_thread = context ? CreateThread(nullptr, 0, ThreadMain, context, 0, nullptr) : nullptr;
            if (!g_thread)
            {
                delete context;
                FreeLibrary(pinned);
                log::Error(L"Could not create the RPC thread");
                CloseHandlesLocked();
                return false;
            }
            return true;
        }
    }

    bool Start()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        return StartLocked();
    }

    void Stop(DWORD timeoutMs)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_thread)
            return;
        SetEvent(g_stopEvent);
        if (WaitForSingleObject(g_thread, timeoutMs) != WAIT_OBJECT_0)
        {
            // dont close the handles here, the thread still uses them and will exit by itself.
            // (old code closed everything after 2s even if the thread was still running)
            log::Warn(L"RPC thread did not stop within " + std::to_wstring(timeoutMs) + L" ms; it will finish in the background");
            return;
        }
        CloseHandlesLocked();
    }

    void RequestUpdate()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (StartLocked())
            SetEvent(g_updateEvent);
    }
}
