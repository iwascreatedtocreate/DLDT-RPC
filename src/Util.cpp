#include "Util.h"

#include <climits>
#include <cstdio>
#include <iterator>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace dldt
{
    HMODULE ThisModule()
    {
        return reinterpret_cast<HMODULE>(&__ImageBase);
    }

    namespace
    {
        std::wstring ModulePath()
        {
            std::wstring buffer(MAX_PATH, L'\0');
            for (;;)
            {
                DWORD length = GetModuleFileNameW(ThisModule(), buffer.data(), static_cast<DWORD>(buffer.size()));
                if (length == 0)
                    return L"";
                if (length < buffer.size())
                {
                    buffer.resize(length);
                    return buffer;
                }
                if (buffer.size() >= 32768)
                    return L"";
                buffer.resize(buffer.size() * 2);
            }
        }

        bool IsSpace(wchar_t ch)
        {
            return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == L'\v' || ch == L'\f' || ch == 0xFEFF;
        }
    }

    std::wstring ModuleDirectory()
    {
        static const std::wstring directory = []
        {
            std::wstring path = ModulePath();
            size_t slash = path.find_last_of(L"\\/");
            return slash == std::wstring::npos ? path : path.substr(0, slash);
        }();
        return directory;
    }

    std::wstring Utf8ToWide(const std::string& value)
    {
        if (value.empty() || value.size() > INT_MAX)
            return L"";
        int size = static_cast<int>(value.size());
        int length = MultiByteToWideChar(CP_UTF8, 0, value.data(), size, nullptr, 0);
        if (length <= 0)
            return L"";
        std::wstring out(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, value.data(), size, out.data(), length);
        return out;
    }

    std::string WideToUtf8(const std::wstring& value)
    {
        if (value.empty() || value.size() > INT_MAX)
            return "";
        int size = static_cast<int>(value.size());
        int length = WideCharToMultiByte(CP_UTF8, 0, value.data(), size, nullptr, 0, nullptr, nullptr);
        if (length <= 0)
            return "";
        std::string out(static_cast<size_t>(length), '\0');
        WideCharToMultiByte(CP_UTF8, 0, value.data(), size, out.data(), length, nullptr, nullptr);
        return out;
    }

    std::wstring ToLower(std::wstring value)
    {
        // keeps the same length, EditorMonitor relies on that (finds the index in the
        // lowered title and uses it on the original one). dont swap this for something that can change length
        if (!value.empty() && value.size() <= MAXDWORD)
            CharLowerBuffW(value.data(), static_cast<DWORD>(value.size()));
        return value;
    }

    std::wstring Trim(const std::wstring& value)
    {
        size_t begin = 0;
        size_t end = value.size();
        while (begin < end && IsSpace(value[begin]))
            ++begin;
        while (end > begin && IsSpace(value[end - 1]))
            --end;
        return value.substr(begin, end - begin);
    }

    bool StartsWithI(const std::wstring& value, const std::wstring& prefix)
    {
        if (value.size() < prefix.size())
            return false;
        return ToLower(value.substr(0, prefix.size())) == ToLower(prefix);
    }

    std::vector<std::wstring> SplitList(const std::wstring& value)
    {
        std::vector<std::wstring> items;
        size_t start = 0;
        for (;;)
        {
            size_t end = value.find_first_of(L";,", start);
            std::wstring item = Trim(value.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start));
            if (!item.empty())
                items.push_back(ToLower(item));
            if (end == std::wstring::npos)
                break;
            start = end + 1;
        }
        return items;
    }

    std::wstring JoinList(const std::vector<std::wstring>& items)
    {
        std::wstring out;
        for (const std::wstring& item : items)
        {
            if (!out.empty())
                out += L';';
            out += item;
        }
        return out;
    }

    std::wstring FileNameFromPath(const std::wstring& path)
    {
        size_t slash = path.find_last_of(L"\\/");
        return slash == std::wstring::npos ? path : path.substr(slash + 1);
    }

    std::wstring MaskUserProfile(const std::wstring& path)
    {
        wchar_t profile[MAX_PATH * 2]{};
        DWORD length = GetEnvironmentVariableW(L"USERPROFILE", profile, static_cast<DWORD>(std::size(profile)));
        if (length == 0 || length >= std::size(profile))
            return path;
        std::wstring prefix(profile, length);
        while (!prefix.empty() && (prefix.back() == L'\\' || prefix.back() == L'/'))
            prefix.pop_back();
        if (prefix.empty() || !StartsWithI(path, prefix))
            return path;
        if (path.size() > prefix.size() && path[prefix.size()] != L'\\' && path[prefix.size()] != L'/')
            return path;
        return L"~" + path.substr(prefix.size());
    }

    std::string JsonEscape(const std::string& value)
    {
        std::string out;
        out.reserve(value.size() + 8);
        for (char ch : value)
        {
            switch (ch)
            {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (static_cast<unsigned char>(ch) < 0x20)
                {
                    // used to just turn these into spaces, proper \u escape now
                    char escaped[8]{};
                    sprintf_s(escaped, "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(ch)));
                    out += escaped;
                }
                else
                {
                    out += ch;
                }
                break;
            }
        }
        return out;
    }

    std::string TruncateUtf8(const std::string& value, size_t maxBytes)
    {
        if (value.size() <= maxBytes)
            return value;
        if (maxBytes < 4)
            return value.substr(0, 0);
        size_t cut = maxBytes - 3;
        // dont cut in the middle of a multibyte char (10xxxxxx = continuation byte)
        while (cut > 0 && (static_cast<unsigned char>(value[cut]) & 0xC0) == 0x80)
            --cut;
        return value.substr(0, cut) + "...";
    }

    std::wstring ToHex(unsigned long long value)
    {
        wchar_t buffer[24]{};
        swprintf_s(buffer, L"0x%llX", value);
        return buffer;
    }
}
