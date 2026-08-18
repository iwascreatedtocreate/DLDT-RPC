#include "DiscordIpc.h"
#include "Log.h"
#include "Util.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <iterator>

namespace dldt
{
    namespace
    {
        enum Opcode : uint32_t
        {
            OpHandshake = 0,
            OpFrame = 1,
            OpClose = 2,
            OpPing = 3,
            OpPong = 4,
        };

#pragma pack(push, 1)
        struct FrameHeader
        {
            uint32_t opcode;
            uint32_t length;
        };
#pragma pack(pop)

        constexpr int kPipeCount = 10;
        constexpr uint32_t kMaxFrameBytes = 64 * 1024; // dont trust the length field, cap it
        constexpr DWORD kIoTimeoutMs = 2000;
        constexpr DWORD kHandshakeTimeoutMs = 5000;
        constexpr DWORD kMinBackoffMs = 2000;
        constexpr DWORD kMaxBackoffMs = 60000;
        constexpr DWORD kRejectedBackoffMs = 60000; // discord kicked us (bad client id etc), no point retrying fast

        // tiny json reader, only enough for evt / cmd / code / message.
        // todo: pull in a real json lib if we ever need more than this

        size_t FindValue(const std::string& json, const char* key)
        {
            std::string needle = std::string("\"") + key + "\"";
            size_t pos = 0;
            while ((pos = json.find(needle, pos)) != std::string::npos)
            {
                size_t p = pos + needle.size();
                while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p])))
                    ++p;
                if (p < json.size() && json[p] == ':')
                {
                    ++p;
                    while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p])))
                        ++p;
                    return p;
                }
                pos = p;
            }
            return std::string::npos;
        }

        void AppendUtf8(std::string& out, unsigned codePoint)
        {
            if (codePoint < 0x80)
            {
                out += static_cast<char>(codePoint);
            }
            else if (codePoint < 0x800)
            {
                out += static_cast<char>(0xC0 | (codePoint >> 6));
                out += static_cast<char>(0x80 | (codePoint & 0x3F));
            }
            else if (codePoint >= 0xD800 && codePoint <= 0xDFFF)
            {
                out += '?';
            }
            else
            {
                out += static_cast<char>(0xE0 | (codePoint >> 12));
                out += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (codePoint & 0x3F));
            }
        }

        std::string JsonString(const std::string& json, const char* key)
        {
            size_t p = FindValue(json, key);
            if (p == std::string::npos || p >= json.size() || json[p] != '"')
                return "";
            std::string out;
            for (++p; p < json.size() && json[p] != '"'; ++p)
            {
                char ch = json[p];
                if (ch != '\\' || p + 1 >= json.size())
                {
                    out += ch;
                    continue;
                }
                char escaped = json[++p];
                switch (escaped)
                {
                case 'n':
                    out += '\n';
                    break;
                case 'r':
                    out += '\r';
                    break;
                case 't':
                    out += '\t';
                    break;
                case 'b':
                case 'f':
                    out += ' ';
                    break;
                case 'u':
                    if (p + 4 < json.size())
                    {
                        AppendUtf8(out, static_cast<unsigned>(std::strtoul(json.substr(p + 1, 4).c_str(), nullptr, 16)));
                        p += 4;
                    }
                    break;
                default:
                    out += escaped;
                    break;
                }
            }
            return out;
        }

        long long JsonNumber(const std::string& json, const char* key)
        {
            size_t p = FindValue(json, key);
            if (p == std::string::npos)
                return 0;
            return std::strtoll(json.c_str() + p, nullptr, 10);
        }

        std::wstring Describe(const std::string& payload)
        {
            long long code = JsonNumber(payload, "code");
            std::string message = JsonString(payload, "message");
            return L"code " + std::to_wstring(code) + L": " + (message.empty() ? L"(no message)" : Utf8ToWide(message));
        }
    }

    DiscordIpc::DiscordIpc()
    {
        m_ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }

    DiscordIpc::~DiscordIpc()
    {
        Disconnect();
        if (m_ioEvent)
            CloseHandle(m_ioEvent);
    }

    void DiscordIpc::Configure(const std::string& clientId, bool verifyServer, const std::vector<std::wstring>& allowedServers)
    {
        if (m_configured && clientId == m_clientId && verifyServer == m_verifyServer && allowedServers == m_allowedServers)
            return;
        bool wasConnected = m_pipe != INVALID_HANDLE_VALUE;
        m_configured = true;
        m_clientId = clientId;
        m_verifyServer = verifyServer;
        m_allowedServers = allowedServers;
        if (wasConnected)
        {
            log::Info(L"Discord connection settings changed; reconnecting");
            Disconnect();
        }
        // new settings -> try right away
        m_backoffMs = 0;
        m_nextAttemptTick = 0;
        m_loggedUnavailable = false;
        m_lastRejectMessage.clear();
    }

    bool DiscordIpc::EnsureConnected()
    {
        if (m_ready)
            return true;
        if (GetTickCount64() < m_nextAttemptTick)
            return false;
        return Connect();
    }

    bool DiscordIpc::Connect()
    {
        Disconnect();
        if (!m_ioEvent)
        {
            log::Error(L"Could not create the I/O event for the Discord pipe");
            ScheduleRetry(kMaxBackoffMs);
            return false;
        }
        if (m_clientId.empty())
        {
            if (!m_loggedUnavailable)
                log::Error(L"ClientId is empty in the INI; cannot connect to Discord");
            m_loggedUnavailable = true;
            ScheduleRetry(kMaxBackoffMs);
            return false;
        }

        int index = -1;
        m_pipe = OpenPipe(index);
        if (m_pipe == INVALID_HANDLE_VALUE)
        {
            if (!m_loggedUnavailable)
                log::Info(L"No usable Discord IPC pipe found (is Discord running?); will keep retrying");
            m_loggedUnavailable = true;
            ScheduleRetry(0);
            return false;
        }

        std::string handshake = "{\"v\":1,\"client_id\":\"" + JsonEscape(m_clientId) + "\"}";
        if (!WriteFrame(OpHandshake, handshake))
        {
            log::Warn(L"Discord handshake could not be sent");
            Fail();
            return false;
        }

        ULONGLONG deadline = GetTickCount64() + kHandshakeTimeoutMs;
        while (!m_ready)
        {
            ULONGLONG now = GetTickCount64();
            uint32_t opcode = 0;
            std::string payload;
            if (now >= deadline || !ReadFrame(opcode, payload, static_cast<DWORD>(deadline - now)))
            {
                log::Warn(L"Discord did not answer the handshake");
                Fail();
                return false;
            }
            if (!HandleFrame(opcode, payload))
            {
                Fail();
                return false;
            }
        }

        ++m_generation;
        m_backoffMs = 0;
        m_loggedUnavailable = false;
        m_lastRejectMessage.clear();
        log::Info(L"Connected to Discord (discord-ipc-" + std::to_wstring(index) + L")");
        return true;
    }

    HANDLE DiscordIpc::OpenPipe(int& index)
    {
        for (int i = 0; i < kPipeCount; ++i)
        {
            std::wstring name = L"\\\\.\\pipe\\discord-ipc-" + std::to_wstring(i);
            // SECURITY_IDENTIFICATION: the server can see who we are but cant impersonate us. this was missing before
            // todo: ERROR_PIPE_BUSY -> WaitNamedPipe? never seen it happen, just skips to the next pipe for now
            HANDLE pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (pipe == INVALID_HANDLE_VALUE)
                continue;
            if (m_verifyServer && !IsTrustedServer(pipe, i))
            {
                CloseHandle(pipe);
                continue;
            }
            index = i;
            return pipe;
        }
        return INVALID_HANDLE_VALUE;
    }

    bool DiscordIpc::IsTrustedServer(HANDLE pipe, int index)
    {
        // note: OpenProcess fails if discord runs as admin and the editor doesnt. we reject it then,
        // the warning below tells the user to set VerifyDiscordProcess=0
        ULONG pid = 0;
        std::wstring exe;
        if (GetNamedPipeServerProcessId(pipe, &pid))
        {
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (process)
            {
                wchar_t path[MAX_PATH * 4]{};
                DWORD size = static_cast<DWORD>(std::size(path));
                if (QueryFullProcessImageNameW(process, 0, path, &size))
                    exe = FileNameFromPath(std::wstring(path, size));
                CloseHandle(process);
            }
        }

        std::wstring lowerExe = ToLower(exe);
        if (!lowerExe.empty() && std::find(m_allowedServers.begin(), m_allowedServers.end(), lowerExe) != m_allowedServers.end())
            return true;

        std::wstring message = L"Ignoring discord-ipc-" + std::to_wstring(index) + L": it is owned by '" +
            (exe.empty() ? L"<unknown>" : exe) + L"' (pid " + std::to_wstring(pid) +
            L"), which is not in DiscordProcesses. Add it to the INI or set VerifyDiscordProcess=0 if you trust it.";
        if (message != m_lastRejectMessage)
        {
            log::Warn(message);
            m_lastRejectMessage = message;
        }
        return false;
    }

    void DiscordIpc::Fail()
    {
        Disconnect();
        DWORD delay = m_closeDelayMs;
        m_closeDelayMs = 0;
        ScheduleRetry(delay);
    }

    void DiscordIpc::ScheduleRetry(DWORD minimumDelayMs)
    {
        m_backoffMs = m_backoffMs == 0 ? kMinBackoffMs : (std::min)(m_backoffMs * 2, kMaxBackoffMs);
        DWORD delay = (std::max)(m_backoffMs, minimumDelayMs);
        m_nextAttemptTick = GetTickCount64() + delay;
        log::Debug(L"Next Discord connection attempt in " + std::to_wstring(delay) + L" ms");
    }

    void DiscordIpc::Disconnect()
    {
        if (m_pipe != INVALID_HANDLE_VALUE)
        {
            CloseHandle(m_pipe);
            m_pipe = INVALID_HANDLE_VALUE;
        }
        m_ready = false;
    }

    bool DiscordIpc::TransferOnce(bool write, char* data, DWORD size, DWORD timeoutMs, DWORD& transferred)
    {
        transferred = 0;
        OVERLAPPED overlapped{};
        overlapped.hEvent = m_ioEvent;
        ResetEvent(m_ioEvent);

        BOOL ok = write ? WriteFile(m_pipe, data, size, nullptr, &overlapped) : ReadFile(m_pipe, data, size, nullptr, &overlapped);
        if (!ok)
        {
            DWORD error = GetLastError();
            if (error == ERROR_IO_PENDING)
            {
                if (WaitForSingleObject(m_ioEvent, timeoutMs) != WAIT_OBJECT_0)
                {
                    // timed out. cancel AND wait for it, otherwise the kernel can still write into
                    // `overlapped` after we return and thats stack garbage
                    CancelIoEx(m_pipe, &overlapped);
                    GetOverlappedResult(m_pipe, &overlapped, &transferred, TRUE);
                    return false;
                }
            }
            else if (error != ERROR_MORE_DATA)
            {
                return false;
            }
        }
        if (!GetOverlappedResult(m_pipe, &overlapped, &transferred, FALSE))
            return GetLastError() == ERROR_MORE_DATA && transferred > 0;
        return true;
    }

    bool DiscordIpc::TransferExact(bool write, char* data, DWORD size, DWORD timeoutMs)
    {
        ULONGLONG deadline = GetTickCount64() + timeoutMs;
        DWORD done = 0;
        while (done < size)
        {
            ULONGLONG now = GetTickCount64();
            if (now >= deadline)
                return false;
            DWORD chunk = 0;
            if (!TransferOnce(write, data + done, size - done, static_cast<DWORD>(deadline - now), chunk) || chunk == 0)
                return false;
            done += chunk;
        }
        return true;
    }

    bool DiscordIpc::WriteFrame(uint32_t opcode, const std::string& payload)
    {
        if (m_pipe == INVALID_HANDLE_VALUE || payload.size() > kMaxFrameBytes)
            return false;
        // fixed: header and payload used to be 2 separate WriteFile calls and two threads could
        // interleave them -> discord drops us. one write now
        FrameHeader header{ opcode, static_cast<uint32_t>(payload.size()) };
        std::string frame(sizeof(header) + payload.size(), '\0');
        std::memcpy(frame.data(), &header, sizeof(header));
        if (!payload.empty())
            std::memcpy(frame.data() + sizeof(header), payload.data(), payload.size());
        return TransferExact(true, frame.data(), static_cast<DWORD>(frame.size()), kIoTimeoutMs);
    }

    bool DiscordIpc::ReadFrame(uint32_t& opcode, std::string& payload, DWORD timeoutMs)
    {
        if (m_pipe == INVALID_HANDLE_VALUE)
            return false;
        FrameHeader header{};
        if (!TransferExact(false, reinterpret_cast<char*>(&header), sizeof(header), timeoutMs))
            return false;
        if (header.length > kMaxFrameBytes)
        {
            log::Warn(L"Discord sent an oversized frame (" + std::to_wstring(header.length) + L" bytes); dropping the connection");
            return false;
        }
        payload.assign(header.length, '\0');
        if (header.length > 0 && !TransferExact(false, payload.data(), header.length, kIoTimeoutMs))
            return false;
        opcode = header.opcode;
        return true;
    }

    bool DiscordIpc::HandleFrame(uint32_t opcode, const std::string& payload)
    {
        switch (opcode)
        {
        case OpPing:
            return WriteFrame(OpPong, payload);
        case OpPong:
            return true;
        case OpClose:
            log::Error(L"Discord closed the connection (" + Describe(payload) + L")");
            m_closeDelayMs = kRejectedBackoffMs;
            return false;
        case OpFrame:
        {
            std::string evt = JsonString(payload, "evt");
            std::string cmd = JsonString(payload, "cmd");
            if (evt == "READY")
            {
                m_ready = true;
            }
            else if (evt == "ERROR")
            {
                log::Warn(L"Discord rejected " + Utf8ToWide(cmd.empty() ? std::string("a request") : cmd) + L" (" + Describe(payload) + L")");
            }
            else
            {
                log::Debug(L"Discord reply: " + Utf8ToWide(cmd) + (evt.empty() ? L"" : L" / " + Utf8ToWide(evt)));
            }
            return true;
        }
        default:
            log::Warn(L"Discord sent unknown opcode " + std::to_wstring(opcode));
            return true;
        }
    }

    void DiscordIpc::Pump()
    {
        // capped so we dont sit here forever if discord spams us
        for (int i = 0; i < 32 && m_pipe != INVALID_HANDLE_VALUE; ++i)
        {
            DWORD available = 0;
            if (!PeekNamedPipe(m_pipe, nullptr, 0, nullptr, &available, nullptr))
            {
                log::Warn(L"Lost the connection to Discord");
                Fail();
                return;
            }
            if (available < sizeof(FrameHeader))
                return;
            uint32_t opcode = 0;
            std::string payload;
            if (!ReadFrame(opcode, payload, kIoTimeoutMs))
            {
                log::Warn(L"Could not read a reply from Discord; reconnecting");
                Fail();
                return;
            }
            if (!HandleFrame(opcode, payload))
            {
                Fail();
                return;
            }
        }
    }

    bool DiscordIpc::SetActivity(const std::string& activityJson)
    {
        if (!m_ready)
            return false;
        std::string payload = "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(GetCurrentProcessId()) +
            ",\"activity\":" + activityJson + "},\"nonce\":\"" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(++m_nonce) + "\"}";
        if (!WriteFrame(OpFrame, payload))
        {
            log::Warn(L"Could not send the activity to Discord; reconnecting");
            Fail();
            return false;
        }
        // the error for this request (if any) usually shows up a bit later, next Pump() catches it
        Pump();
        return m_ready;
    }

    void DiscordIpc::ClearActivity()
    {
        if (m_ready)
            SetActivity("null");
    }
}
