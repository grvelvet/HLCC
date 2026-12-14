#include "core/database.hpp"

#include <windows.h>

#include <algorithm>
#include <charconv>
#include <fstream>
#include <memory>
#include <ranges>

#include "core/log.hpp"

namespace subs {

namespace {
constexpr char AsciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}
constexpr char AsciiUpper(char c) noexcept {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c;
}
} // namespace

std::string Database::NormalizeKey(std::string_view sv) {
    while (!sv.empty() && (sv.front() == '!' || sv.front() == '*' || sv.front() == '#' ||
                           sv.front() == '@' || sv.front() == '/' || sv.front() == '\\')) {
        sv.remove_prefix(1);
    }
    std::string s(sv);
    for (char& c : s) {
        c = (c == '\\') ? '/' : AsciiLower(c);
    }
    if (s.starts_with("sound/")) s.erase(0, 6);
    if (s.ends_with(".wav") || s.ends_with(".mp3")) s.erase(s.size() - 4);
    return s;
}

std::string Database::UnescapeNewlines(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size() && s[i + 1] == 'n') {
            out.push_back('\n');
            ++i;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::string_view Database::StripBom(std::string_view sv) noexcept {
    if (sv.starts_with("\xEF\xBB\xBF")) sv.remove_prefix(3);
    return sv;
}

std::expected<size_t, std::string> Database::LoadSubtitlesTsv(const std::string& path) {
    std::ifstream f(core::PathFromUtf8(path), std::ios::binary);
    if (!f) return std::unexpected("Could not open subtitles TSV: " + path);
    StringMap<SubtitleEntry> parsed;
    size_t count = 0;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string_view sv = StripBom(line);
        if (sv.empty() || sv.front() == '#') continue;

        std::string_view cols[3]{};
        size_t n = 0;
        for (auto part : sv | std::views::split('\t')) {
            if (n < 2) {
                cols[n++] = std::string_view(part.begin(), part.end());
            } else {
                cols[2] = sv.substr(static_cast<size_t>(part.begin() - sv.data()));
                n = 3;
                break;
            }
        }
        if (n < 3) continue;

        std::string key = NormalizeKey(cols[0]);
        uint32_t dur = 0;
        std::string_view durSv = Config::TrimView(cols[1]);
        if (!durSv.empty()) {
            auto [ptr, ec] = std::from_chars(durSv.data(), durSv.data() + durSv.size(), dur);
            if (ec != std::errc{} || ptr != durSv.data() + durSv.size()) {
                dur = 0;
            }
        }
        if (dur == 0) dur = 2000;
        std::string txt = UnescapeNewlines(cols[2]);
        if (!key.empty() && !txt.empty()) {
            parsed[std::move(key)] = {dur, std::move(txt)};
            ++count;
        }
    }
    if (f.bad()) return std::unexpected("I/O error reading subtitles TSV: " + path);
    for (auto& [k, v] : parsed) {
        subtitles[k] = std::move(v);
    }
    return count;
}

std::string Database::UpperTrimTitleKey(std::string_view raw) {
    std::string out(Config::TrimView(raw));
    for (char& c : out) c = AsciiUpper(c);
    return out;
}

std::expected<size_t, std::string> Database::LoadTitlesTsv(const std::string& path) {
    std::ifstream f(core::PathFromUtf8(path), std::ios::binary);
    if (!f) return std::unexpected("Could not open titles TSV: " + path);
    StringMap<std::string> parsed;
    size_t count = 0;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string_view sv = StripBom(line);
        if (sv.empty() || sv.front() == '#') continue;
        size_t t1 = sv.find('\t');
        if (t1 == std::string_view::npos) continue;
        std::string key = UpperTrimTitleKey(sv.substr(0, t1));
        std::string txt = UnescapeNewlines(sv.substr(t1 + 1));
        if (!key.empty()) {
            parsed[std::move(key)] = std::move(txt);
            ++count;
        }
    }
    if (f.bad()) return std::unexpected("I/O error reading titles TSV: " + path);
    for (auto& [k, v] : parsed) {
        titles[k] = std::move(v);
    }
    return count;
}

std::vector<std::string> Database::GlobDir(const std::string& dir, const std::string& pattern) {
    std::vector<std::string> files;
    WIN32_FIND_DATAW fd{};
    std::wstring queryW = core::PathFromUtf8(dir + "\\" + pattern).wstring();
    HANDLE raw = FindFirstFileW(queryW.c_str(), &fd);
    if (raw == INVALID_HANDLE_VALUE) return files;
    struct FindCloser {
        void operator()(HANDLE h) const noexcept {
            if (h && h != INVALID_HANDLE_VALUE) FindClose(h);
        }
    };
    std::unique_ptr<void, FindCloser> hGuard(raw);
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            files.push_back(dir + "\\" + core::WideToUtf8(fd.cFileName));
        }
    } while (FindNextFileW(hGuard.get(), &fd));
    std::ranges::sort(files);
    return files;
}

std::string Database::ReadLiblistFallbackDir(const std::string& dir) {
    std::ifstream f(core::PathFromUtf8(dir + "\\liblist.gam"), std::ios::binary);
    if (!f.is_open()) return "";
    std::string line;
    while (std::getline(f, line)) {
        std::string_view sv = Config::TrimView(line);
        if (sv.size() <= 12 || Config::Lower(sv.substr(0, 12)) != "fallback_dir") continue;
        if (sv[12] != ' ' && sv[12] != '\t' && sv[12] != '"') continue;
        size_t q1 = sv.find('"', 12);
        if (q1 == std::string_view::npos) continue;
        size_t q2 = sv.find('"', q1 + 1);
        if (q2 != std::string_view::npos && q2 > q1 + 1) {
            return std::string(sv.substr(q1 + 1, q2 - q1 - 1));
        }
    }
    return "";
}

ReloadResult Database::ReloadAll(const std::string& exeDir, const std::string& gameDir, const Config& cfg) {
    Database tmp;
    ReloadResult rr{};
    bool anyTitleFilesFound = false;
    bool anyTitleFailed = false;

    auto loadDir = [&](const std::string& modName) {
        if (modName.empty()) return;
        std::string hlccDir = exeDir + "\\hlcc\\" + modName;
        std::string legacyDir = exeDir + "\\" + modName;

        auto hlccSubs = GlobDir(hlccDir, cfg.subtitles_pattern);
        auto subFiles = !hlccSubs.empty() ? std::move(hlccSubs) : GlobDir(legacyDir, cfg.subtitles_pattern);
        for (const auto& f : subFiles) {
            if (tmp.LoadSubtitlesTsv(f).has_value()) rr.subsLoaded = true;
        }

        auto hlccTitles = GlobDir(hlccDir, cfg.titles_pattern);
        auto titleFiles = !hlccTitles.empty() ? std::move(hlccTitles) : GlobDir(legacyDir, cfg.titles_pattern);
        if (!titleFiles.empty()) anyTitleFilesFound = true;
        for (const auto& f : titleFiles) {
            if (tmp.LoadTitlesTsv(f).has_value()) rr.titlesLoaded = true;
            else anyTitleFailed = true;
        }
    };

    std::string baseFallback = Config::Lower(cfg.fallback_dir);
    std::string gameLower = Config::Lower(gameDir);
    loadDir(cfg.fallback_dir);

    if (!gameDir.empty() && gameLower != baseFallback) {
        std::string libFallback = ReadLiblistFallbackDir(exeDir + "\\" + gameDir);
        std::string libLower = Config::Lower(libFallback);
        if (!libFallback.empty() && libLower != baseFallback && libLower != gameLower) {
            loadDir(libFallback);
        }
        loadDir(gameDir);
    }

    if (rr.subsLoaded) {
        subtitles.swap(tmp.subtitles);
    }
    if (rr.titlesLoaded) {
        titles.swap(tmp.titles);
    } else if (rr.subsLoaded && !anyTitleFilesFound && !anyTitleFailed) {
        titles.clear();
        rr.titlesCleared = true;
    }
    return rr;
}

const SubtitleEntry* Database::FindSubtitle(std::string_view rawKey, std::string& outNorm) const {
    outNorm = NormalizeKey(rawKey);
    if (auto it = subtitles.find(outNorm); it != subtitles.end()) return &it->second;
    std::string_view nv(outNorm);
    if (size_t sl = nv.rfind('/'); sl != std::string_view::npos) {
        if (auto it2 = subtitles.find(nv.substr(sl + 1)); it2 != subtitles.end()) {
            return &it2->second;
        }
    }
    return nullptr;
}

} // namespace subs
