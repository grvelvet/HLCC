#include "core/caption_state.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <vector>

#include "core/log.hpp"

namespace core {

namespace {
bool HasDeathWordToken(std::string_view base, std::string_view tok) noexcept {
    size_t pos = 0;
    while ((pos = base.find(tok, pos)) != std::string_view::npos) {
        bool leftOk = (pos == 0) || !std::isalpha(static_cast<unsigned char>(base[pos - 1]));
        size_t end = pos + tok.size();
        bool rightOk = (end >= base.size()) || !std::isalpha(static_cast<unsigned char>(base[end]));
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
    while (!norm.empty() && (std::isdigit(static_cast<unsigned char>(norm.back())) || norm.back() == '_')) {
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
    AcquireSRWLockExclusive(&lock);
    std::string fbDir = subs::Database::ReadLiblistFallbackDir(exeDir + "\\" + activeGameDir);
    auto res = cfg.LoadIni(iniPath, activeGameDir, fbDir);
    SetLogContext(cfg.debug_log, exeDir);
    if (!res) {
        LogMsg("[ini] %s", res.error().c_str());
    }
    if (reloadDb) {
        wavDurationCache.clear();
        loggedMissingSounds.clear();
        db.ReloadAll(exeDir, activeGameDir, cfg);
        LogMsg("[reload] gameDir=%s fb=%s hudScale=%.2f compact=%d flash=%d hev=%d restoreHev=%d subs=%zu titles=%zu roles=%zu",
               activeGameDir.c_str(), fbDir.c_str(), cfg.hud_scale,
               static_cast<int>(cfg.hud_compact_armor), static_cast<int>(cfg.enable_gl_flashlight),
               static_cast<int>(cfg.enable_hev), static_cast<int>(cfg.restore_unused_hev),
               db.subtitles.size(), db.titles.size(), cfg.roles.size());
    }
    ReleaseSRWLockExclusive(&lock);
    return res.has_value();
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
    if (GetFileAttributesExA(pathCopy.c_str(), GetFileExInfoStandard, &fad)) {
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
