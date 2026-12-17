#pragma once

/**
 * @file caption_state.hpp
 * @brief Pure subtitle runtime state (no OpenGL or GoldSrc dependencies).
 *
 * Holds active captions, localized chapter titles, INI/TSV databases,
 * game-time clock state, cooldowns, and thread synchronization.
 */

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/config.hpp"
#include "core/database.hpp"

namespace core {

struct CaptionPage {
    std::wstring text;
    ULONGLONG start_ms = 0;
    ULONGLONG end_ms = 0;
};

struct ActiveCaption {
    std::wstring text;
    subs::Rgb color;
    subs::RoleCat cat = subs::RoleCat::NPC;
    ULONGLONG start_ms = 0;    // in CaptionState::gameMs units
    ULONGLONG expire_ms = 0;   // in CaptionState::gameMs units
    std::string key;           // normalized sound key
    int entnum = -1;           // emitting entity (-1 = unknown)
    int channel = -1;          // engine sound channel
    bool hasOrigin = false;
    float origin[3] = {0.0f, 0.0f, 0.0f};
    float fadeDist = 0.0f;     // >0: smoothly fade out if player moves beyond this distance
    std::vector<CaptionPage> pages;
    int cachedWrapW = 0;
    int cachedMaxLines = -1;
};

struct ActiveTitle {
    std::string key;
    std::wstring text;
    float x = -1.0f;
    float y = -1.0f;
    uint8_t r = 220, g = 220, b = 220;
    ULONGLONG start_ms = 0;
    ULONGLONG fadein_ms = 200;
    ULONGLONG hold_ms = 3000;
    ULONGLONG fadeout_ms = 1000;
};

enum class AudioLogStatus : uint8_t {
    Matched = 0,
    Skipped = 1,
    Missed = 2
};

struct AudioLogEntry {
    std::string rawName;
    std::string normKey;
    std::string detail; // matched UTF-8 subtitle text, or skip reason
    AudioLogStatus status = AudioLogStatus::Matched;
    subs::RoleCat cat = subs::RoleCat::NPC;
    float dist = 0.0f;
    float vol = 0.0f;
    float occ = 1.0f;
    uint32_t durMs = 0;
    ULONGLONG tickMs = 0;
};

inline bool IsSfxCat(subs::RoleCat c) noexcept {
    return c == subs::RoleCat::SFX || c == subs::RoleCat::SFX_DANGER;
}

inline int CaptionPriority(subs::RoleCat c) noexcept {
    switch (c) {
        case subs::RoleCat::VOX:        return 8;
        case subs::RoleCat::HEV:        return 7;
        case subs::RoleCat::NPC:        return 5;
        case subs::RoleCat::SFX_DANGER: return 2;
        case subs::RoleCat::SFX:        return 1;
    }
    return 0;
}

/**
 * @brief Selects the lowest-priority caption to evict while preserving the newest entry.
 * @pre !captions.empty() (returns 0 if empty).
 */
inline size_t SelectEvictionIndex(const std::deque<ActiveCaption>& captions) noexcept {
    if (captions.empty() || captions.size() == 1) return 0;
    size_t bestIdx = 0;
    int bestPrio = CaptionPriority(captions[0].cat);
    for (size_t i = 1; i + 1 < captions.size(); ++i) {
        int prio = CaptionPriority(captions[i].cat);
        if (prio < bestPrio) {
            bestPrio = prio;
            bestIdx = i;
        }
    }
    return bestIdx;
}

struct CaptionState {
    SRWLOCK lock = SRWLOCK_INIT;
    subs::Config cfg;
    subs::Database db;

    std::string exeDir;
    std::string activeGameDir = "valve";
    std::string iniPath;
    FILETIME iniMtime{};
    DWORD lastIniCheckTick = 0;
    std::optional<std::string> consoleStyleOverride;
    std::optional<std::string> consoleModeOverride;
    std::optional<bool> consoleDebugOverride;

    std::deque<ActiveCaption> captions;
    std::vector<ActiveTitle> activeTitles;
    std::deque<AudioLogEntry> recentAudio;
    std::wstring toastText;
    ULONGLONG toastUntilRealMs = 0;
    std::string lastCapKey;
    ULONGLONG lastCapMs = 0;
    std::unordered_map<std::string, ULONGLONG> sfxCooldowns;
    std::unordered_map<std::string, uint32_t> wavDurationCache;
    std::unordered_set<std::string> loggedMissingSounds;

    // Game-time clock (ms): advances only while client time advances,
    // so captions freeze while the game is paused / in the menu.
    ULONGLONG gameMs = 1;
    float clockFracMs = 0.0f;
    float clockPrevTime = -1.0f;
    float lastClientTime = 0.0f;
    ULONGLONG lastHudRedrawRealMs = 0;
    ULONGLONG lastTimeAdvanceRealMs = 0;

    std::string SfxGroupKey(std::string_view norm) const;
    void ClearBuffersLocked();
    void InvalidateCaptionPagesLocked();
    void PushAudioLogLocked(AudioLogEntry entry);
    void SetToastLocked(std::wstring msg, ULONGLONG durationMs = 2400);
    size_t DropForChannelLocked(int entnum, int channel, const std::string* keyFilter, bool fadeOut = false);
    bool IsGamePausedLocked(ULONGLONG nowRealMs) const noexcept;
    bool ReloadAllFromDisk(bool reloadDb);
    bool SaveIniToDisk();
    void CheckIniHotReload();
};

} // namespace core
