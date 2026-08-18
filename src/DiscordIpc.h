#pragma once

#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace dldt
{
    class DiscordIpc
    {
    public:
        DiscordIpc();
        DiscordIpc(const DiscordIpc&) = delete;
        DiscordIpc& operator=(const DiscordIpc&) = delete;
        ~DiscordIpc();

        // reconnects if anything changed
        void Configure(const std::string& clientId, bool verifyServer, const std::vector<std::wstring>& allowedServers);

        // true = connected and READY. respects the backoff
        bool EnsureConnected();
        bool IsReady() const { return m_ready; }

        // goes up on every new connection so the service knows to resend
        uint64_t Generation() const { return m_generation; }

        // pass "null" to clear
        bool SetActivity(const std::string& activityJson);
        void ClearActivity();

        // reads whatever discord sent us (errors, pings), doesnt block.
        // old code never read anything back, errors just vanished
        void Pump();

        void Disconnect();

    private:
        bool Connect();
        HANDLE OpenPipe(int& index);
        bool IsTrustedServer(HANDLE pipe, int index);
        void Fail();
        void ScheduleRetry(DWORD minimumDelayMs);

        bool TransferOnce(bool write, char* data, DWORD size, DWORD timeoutMs, DWORD& transferred);
        bool TransferExact(bool write, char* data, DWORD size, DWORD timeoutMs);
        bool WriteFrame(uint32_t opcode, const std::string& payload);
        bool ReadFrame(uint32_t& opcode, std::string& payload, DWORD timeoutMs);
        bool HandleFrame(uint32_t opcode, const std::string& payload);

        HANDLE m_pipe = INVALID_HANDLE_VALUE;
        HANDLE m_ioEvent = nullptr;
        bool m_ready = false;
        uint64_t m_generation = 0;
        uint64_t m_nonce = 0;

        std::string m_clientId;
        bool m_verifyServer = true;
        std::vector<std::wstring> m_allowedServers;
        bool m_configured = false;

        ULONGLONG m_nextAttemptTick = 0;
        DWORD m_backoffMs = 0;
        DWORD m_closeDelayMs = 0;
        bool m_loggedUnavailable = false;
        std::wstring m_lastRejectMessage;
    };
}
