#include "core/caption_state.hpp"

#include <algorithm>
#include <string_view>
#include <vector>

#include "core/log.hpp"

namespace core {

namespace {
constexpr bool AsciiIsAlpha(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
constexpr bool AsciiIsDigit(char c) noexcept {
    return c >= '0' && c <= '9';
}
bool HasDeathWordToken(std::string_view base, std::string_view tok) noexcept {
    size_t pos = 0;
    while ((pos = base.find(tok, pos)) != std::string_view::npos) {
        bool leftOk = (pos == 0) || !AsciiIsAlpha(base[pos - 1]);
        size_t end = pos + tok.size();
        bool rightOk = (end >= base.size()) || !AsciiIsAlpha(base[end]);
        if (leftOk && rightOk) return true;
        pos = end;
    }
    return false;
}
} // namespace

std::string CaptionState::SfxGroupKey(std::string_view norm) const {
    if (size_t lastSl = norm.rfind('/'); lastSl != std::string_view::npos) {
        size_t prevSl = (lastSl > 0) ? norm.rfind('/', lastSl - 1) : std::string_view::npos;
        std::string_view parentDir = (prevSl == std::string_view::npos)
            ? norm.substr(0, lastSl)
            : norm.substr(prevSl + 1, lastSl - prevSl - 1);
        std::string_view firstDir = norm.substr(0, norm.find('/'));
        std::string_view matchedDir;
        if (cfg.IsCreatureSfxDir(parentDir)) matchedDir = parentDir;
        else if (cfg.IsCreatureSfxDir(firstDir)) matchedDir = firstDir;
        if (!matchedDir.empty()) {
            std::string_view base = norm.substr(lastSl + 1);
            if (HasDeathWordToken(base, "die") || HasDeathWordToken(base, "death")) {
                return std::string(matchedDir) + ":die";
            }
            return std::string(matchedDir);
        }
    }
    while (!norm.empty() && (AsciiIsDigit(norm.back()) || norm.back() == '_')) {
        norm.remove_suffix(1);
    }
    return std::string(norm);
}

void CaptionState::ClearBuffersLocked() {
    captions.clear();
    activeTitles.clear();
    lastCapKey.clear();
    lastCapMs = 0;
    sfxCooldowns.clear();
}

void CaptionState::InvalidateCaptionPagesLocked() {
    for (auto& c : captions) {
        c.pages.clear();
        c.cachedWrapW = 0;
        c.cachedMaxLines = -1;
    }
}

void CaptionState::PushAudioLogLocked(AudioLogEntry entry) {
    constexpr size_t kMaxRecentAudio = 200;
    recentAudio.push_front(std::move(entry));
    while (recentAudio.size() > kMaxRecentAudio) {
        recentAudio.pop_back();
    }
}

void CaptionState::SetToastLocked(std::wstring msg, ULONGLONG durationMs) {
    toastText = std::move(msg);
    toastUntilRealMs = GetTickCount64() + durationMs;
}

size_t CaptionState::DropForChannelLocked(int entnum, int channel, const std::string* keyFilter, bool fadeOut) {
    auto matches = [&](const ActiveCaption& c) {
        if (c.entnum != entnum || c.channel != channel) return false;
        if (!keyFilter && c.cat == subs::RoleCat::HEV) return false;
        return !keyFilter || c.key == *keyFilter;
    };
    size_t affected = 0;
    if (fadeOut) {
        const ULONGLONG fadeExpire = gameMs + 220ULL;
        for (auto& c : captions) {
            if (matches(c) && c.expire_ms > fadeExpire) {
                c.expire_ms = fadeExpire;
                if (!c.pages.empty()) {
                    while (c.pages.size() > 1 && c.pages.back().start_ms >= fadeExpire) {
                        c.pages.pop_back();
                    }
                    c.pages.back().end_ms = std::min(c.pages.back().end_ms, fadeExpire);
                }
                ++affected;
            }
        }
    } else {
        affected = std::erase_if(captions, matches);
    }
    if (affected > 0 && (keyFilter ? (lastCapKey == *keyFilter) : true)) {
        lastCapKey.clear();
    }
    return affected;
}

bool CaptionState::IsGamePausedLocked(ULONGLONG nowRealMs) const noexcept {
    if (lastHudRedrawRealMs == 0 || nowRealMs < lastHudRedrawRealMs || (nowRealMs - lastHudRedrawRealMs) > 180) return true;
    if (lastTimeAdvanceRealMs == 0 || nowRealMs < lastTimeAdvanceRealMs || (nowRealMs - lastTimeAdvanceRealMs) > 180) return true;
    return false;
}

bool CaptionState::ReloadAllFromDisk(bool reloadDb) {
    AcquireSRWLockShared(&lock);
    std::string exeDirCopy = exeDir;
    std::string gameDirCopy = activeGameDir;
    std::string iniPathCopy = iniPath;
    subs::Config tmpCfg = cfg;
    std::string oldLang = cfg.language;
    std::string oldSubPat = cfg.subtitles_pattern;
    std::string oldTitlePat = cfg.titles_pattern;
    std::string oldFbDir = cfg.fallback_dir;
    std::string oldFontName = cfg.font_name;
    int oldFontSize = cfg.font_size;
    std::string oldStyle = cfg.style;
    ReleaseSRWLockShared(&lock);

    std::string fbDir = subs::Database::ReadLiblistFallbackDir(exeDirCopy + "\\" + gameDirCopy);
    auto res = tmpCfg.LoadIni(iniPathCopy, gameDirCopy, fbDir);

    const bool needDbReload = reloadDb ||
        (res.has_value() && (tmpCfg.language != oldLang ||
                             tmpCfg.subtitles_pattern != oldSubPat ||
                             tmpCfg.titles_pattern != oldTitlePat ||
                             tmpCfg.fallback_dir != oldFbDir));

    subs::Database tmpDb;
    subs::ReloadResult dbRes{};
    if (needDbReload) {
        dbRes = tmpDb.ReloadAll(exeDirCopy, gameDirCopy, tmpCfg);
    }

    bool logEnabled = false;
    float logHudScale = 1.0f;
    int logCompact = 0, logHev = 0, logRestoreHev = 0;
    size_t logSubs = 0, logTitles = 0, logRoles = 0;

    AcquireSRWLockExclusive(&lock);
    if (res.has_value()) {
        cfg = std::move(tmpCfg);
        if (consoleStyleOverride) cfg.style = *consoleStyleOverride;
        if (consoleModeOverride) cfg.captions_mode = *consoleModeOverride;
        if (consoleDebugOverride) cfg.debug_log = *consoleDebugOverride;
    } else if (cfg.roles.empty() || cfg.sfx_creature_groups.empty()) {
        cfg = std::move(tmpCfg);
    }
    if (cfg.font_name != oldFontName || cfg.font_size != oldFontSize || cfg.style != oldStyle) {
        for (auto& c : captions) {
            c.pages.clear();
            c.cachedWrapW = 0;
            c.cachedMaxLines = -1;
        }
    }
    if (needDbReload) {
        wavDurationCache.clear();
        loggedMissingSounds.clear();
        if (dbRes.subsLoaded) db.subtitles.swap(tmpDb.subtitles);
        if (dbRes.titlesLoaded) db.titles.swap(tmpDb.titles);
        else if (dbRes.titlesCleared) db.titles.clear();
    }
    logEnabled = cfg.debug_log;
    logHudScale = cfg.hud_scale;
    logCompact = static_cast<int>(cfg.hud_compact_armor);
    logHev = static_cast<int>(cfg.enable_hev);
    logRestoreHev = static_cast<int>(cfg.restore_unused_hev);
    logSubs = db.subtitles.size();
    logTitles = db.titles.size();
    logRoles = cfg.roles.size();
    ReleaseSRWLockExclusive(&lock);

    SetLogContext(logEnabled, exeDirCopy);
    if (!res) {
        LogMsg("[ini] %s", res.error().c_str());
    }
    if (needDbReload) {
        LogMsg("[reload] gameDir=%s fb=%s hudScale=%.2f compact=%d hev=%d restoreHev=%d subs=%zu titles=%zu roles=%zu",
               gameDirCopy.c_str(), fbDir.c_str(), logHudScale,
               logCompact, logHev, logRestoreHev,
               logSubs, logTitles, logRoles);
    }
    return res.has_value();
}

bool CaptionState::SaveIniToDisk() {
    AcquireSRWLockShared(&lock);
    std::string pathCopy = iniPath;
    std::string gameDirCopy = activeGameDir;
    subs::Config cfgCopy = cfg;
    ReleaseSRWLockShared(&lock);

    auto res = cfgCopy.SaveIniInPlace(pathCopy, gameDirCopy);
    if (!res) {
        LogMsg("[ini] Save failed: %s", res.error().c_str());
        return false;
    }

    WIN32_FILE_ATTRIBUTE_DATA fad{};
    std::wstring pathW = PathFromUtf8(pathCopy).wstring();
    bool hasStat = (GetFileAttributesExW(pathW.c_str(), GetFileExInfoStandard, &fad) != FALSE);

    AcquireSRWLockExclusive(&lock);
    if (hasStat) iniMtime = fad.ftLastWriteTime;
    consoleStyleOverride.reset();
    consoleModeOverride.reset();
    consoleDebugOverride.reset();
    ReleaseSRWLockExclusive(&lock);

    LogMsg("[ini] Saved settings to %s (mod=%s)", pathCopy.c_str(), gameDirCopy.c_str());
    return true;
}

void CaptionState::CheckIniHotReload() {
    DWORD now = GetTickCount();
    AcquireSRWLockExclusive(&lock);
    if (now - lastIniCheckTick < 1000) {
        ReleaseSRWLockExclusive(&lock);
        return;
    }
    lastIniCheckTick = now;
    std::string pathCopy = iniPath;
    FILETIME prevMtime = iniMtime;
    ReleaseSRWLockExclusive(&lock);

    WIN32_FILE_ATTRIBUTE_DATA fad{};
    std::wstring pathW = PathFromUtf8(pathCopy).wstring();
    if (GetFileAttributesExW(pathW.c_str(), GetFileExInfoStandard, &fad)) {
        if (CompareFileTime(&fad.ftLastWriteTime, &prevMtime) != 0) {
            if (ReloadAllFromDisk(false)) {
                AcquireSRWLockExclusive(&lock);
                iniMtime = fad.ftLastWriteTime;
                ReleaseSRWLockExclusive(&lock);
                LogMsg("[cfg] Hot-reloaded subtitles.ini");
            }
        }
    }
}

} // namespace core
