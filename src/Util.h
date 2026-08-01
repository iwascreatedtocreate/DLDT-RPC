#pragma once

#include <windows.h>
#include <string>
#include <vector>

// random string/path stuff used everywhere
namespace dldt
{
    HMODULE ThisModule();
    std::wstring ModuleDirectory();

    std::wstring Utf8ToWide(const std::string& value);
    std::string WideToUtf8(const std::wstring& value);

    std::wstring ToLower(std::wstring value);
    std::wstring Trim(const std::wstring& value);
    bool StartsWithI(const std::wstring& value, const std::wstring& prefix);

    // "a.exe; b.exe,c.exe" -> {"a.exe", "b.exe", "c.exe"}, lowercased and trimmed
    std::vector<std::wstring> SplitList(const std::wstring& value);
    std::wstring JoinList(const std::vector<std::wstring>& items);

    std::wstring FileNameFromPath(const std::wstring& path);
    // C:\Users\<name>\... -> ~\... so we dont leak usernames on peoples profiles
    std::wstring MaskUserProfile(const std::wstring& path);

    std::string JsonEscape(const std::string& value);
    // cuts to maxBytes without breaking a utf-8 char, adds "..." if it had to cut
    std::string TruncateUtf8(const std::string& value, size_t maxBytes);

    std::wstring ToHex(unsigned long long value);
}
