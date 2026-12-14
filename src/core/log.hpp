#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace core {

void SetLogContext(bool enabled, const std::string& exeDir);
void LogMsg(const char* fmt, ...);
std::wstring Utf8ToWide(std::string_view s);
std::string WideToUtf8(std::wstring_view w);
std::filesystem::path PathFromUtf8(std::string_view utf8Path);
std::string ParseCmdlineGameDir();

} // namespace core
