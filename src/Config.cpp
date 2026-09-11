#include "Config.h"
#include "Util.h"

#include <cstring>
#include <cwchar>
#include <map>

namespace dldt
{
    namespace
    {
        constexpr wchar_t kSection[] = L"discordrpc";
        constexpr LONGLONG kMaxIniBytes = 1024 * 1024;

        constexpr wchar_t kDefaultCompilerProcesses[] =
            L"ResPackCompilerConsole_x64_rwdi.exe;MEConv_x64_rwdi.exe;QuestCompilerConsole_x64_rwdi.exe;ResPackCompilerConsole.exe";
        constexpr wchar_t kDefaultPlayerProcesses[] = L"DyingLightPlayer.exe";
        constexpr wchar_t kDefaultDiscordProcesses[] =
            L"Discord.exe;DiscordPTB.exe;DiscordCanary.exe;DiscordDevelopment.exe;Vesktop.exe";

        using IniValues = std::map<std::wstring, std::wstring>;

        bool ReadFileBytes(const std::wstring& path, std::string& out)
        {
            HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE)
                return false;
            LARGE_INTEGER size{};
            bool ok = GetFileSizeEx(file, &size) && size.QuadPart >= 0 && size.QuadPart <= kMaxIniBytes;
            if (ok)
            {
                out.resize(static_cast<size_t>(size.QuadPart));
                DWORD read = 0;
                ok = out.empty() || (ReadFile(file, out.data(), static_cast<DWORD>(out.size()), &read, nullptr) && read == out.size());
            }
            CloseHandle(file);
            return ok;
        }

        // notepad saves utf-8 by default now, GetPrivateProfileString reads that as ansi and
        // turkish chars came out broken. so: utf-16 bom -> utf-8 -> ansi (old ini files)
        std::wstring DecodeText(const std::string& bytes)
        {
            auto byteAt = [&](size_t i) { return static_cast<unsigned char>(bytes[i]); };
            if (bytes.size() >= 2 && byteAt(0) == 0xFF && byteAt(1) == 0xFE)
            {
                std::wstring out((bytes.size() - 2) / 2, L'\0');
                std::memcpy(out.data(), bytes.data() + 2, out.size() * sizeof(wchar_t));
                return out;
            }
            size_t offset = (bytes.size() >= 3 && byteAt(0) == 0xEF && byteAt(1) == 0xBB && byteAt(2) == 0xBF) ? 3 : 0;
            const char* data = bytes.data() + offset;
            int size = static_cast<int>(bytes.size() - offset);
            if (size <= 0)
                return L"";
            UINT codePage = CP_UTF8;
            DWORD flags = MB_ERR_INVALID_CHARS;
            int length = MultiByteToWideChar(codePage, flags, data, size, nullptr, 0);
            if (length <= 0)
            {
                codePage = CP_ACP;
                flags = 0;
                length = MultiByteToWideChar(codePage, flags, data, size, nullptr, 0);
            }
            if (length <= 0)
                return L"";
            std::wstring out(static_cast<size_t>(length), L'\0');
            MultiByteToWideChar(codePage, flags, data, size, out.data(), length);
            return out;
        }

        // no inline ; comments on purpose, values can contain ; (process lists)
        IniValues ParseSection(const std::wstring& text)
        {
            IniValues values;
            bool inSection = false;
            size_t pos = 0;
            while (pos < text.size())
            {
                size_t end = text.find(L'\n', pos);
                std::wstring line = Trim(text.substr(pos, end == std::wstring::npos ? std::wstring::npos : end - pos));
                pos = end == std::wstring::npos ? text.size() : end + 1;

                if (line.empty() || line[0] == L';' || line[0] == L'#')
                    continue;
                if (line[0] == L'[')
                {
                    size_t close = line.find(L']');
                    inSection = close != std::wstring::npos && ToLower(Trim(line.substr(1, close - 1))) == kSection;
                    continue;
                }
                if (!inSection)
                    continue;
                size_t equals = line.find(L'=');
                if (equals == std::wstring::npos)
                    continue;
                std::wstring key = ToLower(Trim(line.substr(0, equals)));
                std::wstring value = Trim(line.substr(equals + 1));
                if (value.size() >= 2 && ((value.front() == L'"' && value.back() == L'"') || (value.front() == L'\'' && value.back() == L'\'')))
                    value = value.substr(1, value.size() - 2);
                if (!key.empty())
                    values.emplace(key, value); // first one wins, same as GetPrivateProfileString did
            }
            return values;
        }

        class Reader
        {
        public:
            explicit Reader(const IniValues& values) : m_values(values) {}

            const std::wstring* Find(const wchar_t* key) const
            {
                auto it = m_values.find(ToLower(key));
                return it == m_values.end() ? nullptr : &it->second;
            }

            void Text(const wchar_t* key, std::string& target) const
            {
                if (const std::wstring* value = Find(key))
                    target = WideToUtf8(*value);
            }

            void List(const wchar_t* key, std::vector<std::wstring>& target) const
            {
                if (const std::wstring* value = Find(key))
                    target = SplitList(*value);
            }

            void Bool(const wchar_t* key, bool& target) const
            {
                const std::wstring* value = Find(key);
                if (!value)
                    return;
                std::wstring lower = ToLower(*value);
                if (lower == L"1" || lower == L"true" || lower == L"yes" || lower == L"on")
                    target = true;
                else if (lower == L"0" || lower == L"false" || lower == L"no" || lower == L"off")
                    target = false;
                else
                    log::Warn(std::wstring(L"INI: ") + key + L"='" + *value + L"' is not a valid on/off value; keeping default");
            }

            void Number(const wchar_t* key, DWORD& target) const
            {
                const std::wstring* value = Find(key);
                if (!value)
                    return;
                // todo: wcstoul happily wraps negative numbers. the clamp in LoadConfig saves us for
                // PollMilliseconds but keep it in mind if another number setting gets added
                wchar_t* end = nullptr;
                unsigned long parsed = wcstoul(value->c_str(), &end, 10);
                if (value->empty() || !end || *end != L'\0')
                {
                    log::Warn(std::wstring(L"INI: ") + key + L"='" + *value + L"' is not a number; keeping default");
                    return;
                }
                target = static_cast<DWORD>(parsed);
            }

        private:
            const IniValues& m_values;
        };

        // make nice ini (with comments this time)
        std::wstring DefaultIniText()
        {
            Config d;
            auto w = [](const std::string& value) { return Utf8ToWide(value); };
            std::wstring s;
            s += L"; DiscordPresence - Discord Rich Presence for Dying Light Developer Tools\r\n";
            s += L"; This file is UTF-8, so any language is fine. Changes are applied while the editor is running.\r\n";
            s += L"\r\n[DiscordRpc]\r\n";
            s += L"; 1 = show presence, 0 = hide it\r\n";
            s += L"Enabled=1\r\n";
            s += L"; Discord application ID that owns the images below\r\n";
            s += L"ClientId=" + w(d.clientId) + L"\r\n";
            s += L"; How often the editor state is checked, in milliseconds (1000 - 60000)\r\n";
            s += L"PollMilliseconds=" + std::to_wstring(d.pollMilliseconds) + L"\r\n";
            s += L"\r\n; Images (asset keys from the Discord application) and their hover texts\r\n";
            s += L"LargeImage=" + w(d.largeImage) + L"\r\n";
            s += L"LargeText=" + w(d.largeText) + L"\r\n";
            s += L"SmallImage=" + w(d.smallImage) + L"\r\n";
            s += L"SmallText=" + w(d.smallText) + L"\r\n";
            s += L"CompilingImage=" + w(d.compilingImage) + L"\r\n";
            s += L"CompilingText=" + w(d.compilingText) + L"\r\n";
            s += L"InGameImage=" + w(d.inGameImage) + L"\r\n";
            s += L"InGameText=" + w(d.inGameText) + L"\r\n";
            s += L"\r\n; Texts shown on the profile (Discord cuts anything longer than 128 characters)\r\n";
            s += L"StateEditing=" + w(d.stateEditing) + L"\r\n";
            s += L"StateIdle=" + w(d.stateIdle) + L"\r\n";
            s += L"StateCompiling=" + w(d.stateCompiling) + L"\r\n";
            s += L"StateInGame=" + w(d.stateInGame) + L"\r\n";
            s += L"WaitingDetails=" + w(d.waitingDetails) + L"\r\n";
            s += L"MainMenuDetails=" + w(d.mainMenuDetails) + L"\r\n";
            s += L"\r\n; 1 = show only the map file name, 0 = full path (your user folder is shown as ~)\r\n";
            s += L"FileNameOnly=1\r\n";
            s += L"\r\n; Detection of compilers and the game player (process names, separated by ;)\r\n";
            s += L"DetectCompiler=1\r\n";
            s += L"DetectPlayer=1\r\n";
            s += std::wstring(L"CompilerProcesses=") + kDefaultCompilerProcesses + L"\r\n";
            s += std::wstring(L"PlayerProcesses=") + kDefaultPlayerProcesses + L"\r\n";
            s += L"\r\n; Security: only talk to a Discord IPC pipe owned by one of these programs\r\n";
            s += L"VerifyDiscordProcess=1\r\n";
            s += std::wstring(L"DiscordProcesses=") + kDefaultDiscordProcesses + L"\r\n";
            s += L"\r\n; Log file detail: Debug, Info, Warn, Error or Off\r\n";
            s += L"LogLevel=Info\r\n";
            return s;
        }

        void WriteDefaultIni(const std::wstring& path)
        {
            HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE)
            {
                if (GetLastError() != ERROR_FILE_EXISTS)
                    log::Warn(L"Could not create default INI at " + path + L" (error " + std::to_wstring(GetLastError()) + L"); using built-in defaults");
                return;
            }
            std::string bytes = "\xEF\xBB\xBF" + WideToUtf8(DefaultIniText());
            DWORD written = 0;
            WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
            CloseHandle(file);
            log::Info(L"Created default INI at " + path);
        }
    }

    Config::Config()
        : compilerProcesses(SplitList(kDefaultCompilerProcesses)),
          playerProcesses(SplitList(kDefaultPlayerProcesses)),
          discordProcesses(SplitList(kDefaultDiscordProcesses))
    {
    }

    std::wstring ConfigPath()
    {
        return ModuleDirectory() + L"\\DiscordPresence.ini";
    }

    Config LoadConfig()
    {
        std::wstring path = ConfigPath();
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
            WriteDefaultIni(path);

        Config config;
        std::string bytes;
        if (!ReadFileBytes(path, bytes))
            return config;

        IniValues values = ParseSection(DecodeText(bytes));
        Reader ini(values);
        ini.Bool(L"Enabled", config.enabled);
        ini.Number(L"PollMilliseconds", config.pollMilliseconds);
        ini.Text(L"ClientId", config.clientId);
        ini.Text(L"LargeImage", config.largeImage);
        ini.Text(L"LargeText", config.largeText);
        ini.Text(L"SmallImage", config.smallImage);
        ini.Text(L"SmallText", config.smallText);
        ini.Text(L"CompilingImage", config.compilingImage);
        ini.Text(L"CompilingText", config.compilingText);
        ini.Text(L"InGameImage", config.inGameImage);
        ini.Text(L"InGameText", config.inGameText);
        ini.Text(L"StateEditing", config.stateEditing);
        ini.Text(L"StateIdle", config.stateIdle);
        ini.Text(L"StateCompiling", config.stateCompiling);
        ini.Text(L"StateInGame", config.stateInGame);
        ini.Text(L"WaitingDetails", config.waitingDetails);
        ini.Text(L"MainMenuDetails", config.mainMenuDetails);
        ini.Bool(L"FileNameOnly", config.fileNameOnly);
        ini.Bool(L"DetectCompiler", config.detectCompiler);
        ini.Bool(L"DetectPlayer", config.detectPlayer);
        ini.List(L"CompilerProcesses", config.compilerProcesses);
        ini.List(L"PlayerProcesses", config.playerProcesses);
        ini.Bool(L"VerifyDiscordProcess", config.verifyDiscordProcess);
        ini.List(L"DiscordProcesses", config.discordProcesses);

        if (const std::wstring* level = ini.Find(L"LogLevel"))
        {
            if (!log::ParseLevel(*level, config.logLevel))
                log::Warn(L"INI: LogLevel='" + *level + L"' is unknown (use Debug, Info, Warn, Error or Off)");
        }

        // fixed: the loop used to clamp this to 1000 max so the ini value did nothing. it's actually used now
        if (config.pollMilliseconds < 1000)
            config.pollMilliseconds = 1000;
        if (config.pollMilliseconds > 60000)
            config.pollMilliseconds = 60000;

        // someone is going to paste the id with a space at the end, trust me
        config.clientId = WideToUtf8(Trim(Utf8ToWide(config.clientId)));
        return config;
    }

    ConfigWatcher::~ConfigWatcher()
    {
        Stop();
    }

    bool ConfigWatcher::Start()
    {
        Stop();
        m_last = ReadStamp();
        m_handle = FindFirstChangeNotificationW(ModuleDirectory().c_str(), FALSE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);
        return m_handle != INVALID_HANDLE_VALUE;
    }

    void ConfigWatcher::Stop()
    {
        if (m_handle != INVALID_HANDLE_VALUE)
        {
            FindCloseChangeNotification(m_handle);
            m_handle = INVALID_HANDLE_VALUE;
        }
    }

    HANDLE ConfigWatcher::Handle() const
    {
        return m_handle == INVALID_HANDLE_VALUE ? nullptr : m_handle;
    }

    bool ConfigWatcher::CheckChanged()
    {
        // if re-arming fails just drop the handle, the service falls back to polling
        if (m_handle != INVALID_HANDLE_VALUE && !FindNextChangeNotification(m_handle))
            Stop();
        Stamp now = ReadStamp();
        if (now == m_last)
            return false;
        m_last = now;
        return true;
    }

    ConfigWatcher::Stamp ConfigWatcher::ReadStamp()
    {
        Stamp stamp;
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (GetFileAttributesExW(ConfigPath().c_str(), GetFileExInfoStandard, &data))
        {
            stamp.exists = true;
            stamp.writeTime = (static_cast<ULONGLONG>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
            stamp.size = (static_cast<ULONGLONG>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
        }
        return stamp;
    }
}
