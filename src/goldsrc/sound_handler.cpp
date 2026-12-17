#include "goldsrc/sound_handler.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string_view>

#include "core/log.hpp"
#include "goldsrc/engine_hooks.hpp"

namespace goldsrc {

namespace {
// GoldSrc sound channels / flags
constexpr int kChanAuto       = 0;
constexpr int kChanStatic     = 6;
constexpr int kSndStop        = 0x20;
constexpr int kSndChangeVol   = 0x40;
constexpr int kSndChangePitch = 0x80;

bool TraceHeightClear(event_api_t* ev, const float viewSnap[3], const float* origin,
                      float zOff, int flags, float& outBestFrac) {
    float start[3] = {viewSnap[0], viewSnap[1], viewSnap[2]};
    float end[3]   = {origin[0], origin[1], origin[2] + zOff};
    float dx = end[0] - start[0];
    float dy = end[1] - start[1];
    float dz = end[2] - start[2];
    float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len <= 24.0f) {
        outBestFrac = 1.0f;
        return true;
    }

    pmtrace_t tr{};
    ev->EV_PlayerTrace(start, end, flags, -1, &tr);
    if (tr.startsolid && !tr.allsolid) {
        float scale = 22.0f / len;
        float nudged[3] = {start[0] + dx * scale, start[1] + dy * scale, start[2] + dz * scale};
        tr = pmtrace_t{};
        ev->EV_PlayerTrace(nudged, end, flags, -1, &tr);
    }
    if (tr.fraction > outBestFrac) outBestFrac = tr.fraction;
    return tr.fraction >= 0.92f;
}

bool IsReadablePtr(const void* p, size_t bytes) noexcept {
    uintptr_t addr = reinterpret_cast<uintptr_t>(p);
    if (addr < 0x10000 || addr > UINTPTR_MAX - bytes) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(p, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    constexpr DWORD kReadMask = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                                PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if ((mbi.Protect & kReadMask) == 0 || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
    uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return addr + bytes <= regionEnd;
}

// Safely reads up to maxLen bytes of a NUL-terminated string across page boundaries.
std::string ReadSafeCString(const char* p, size_t maxLen) {
    std::string out;
    uintptr_t cur = reinterpret_cast<uintptr_t>(p);
    if (cur < 0x10000) return out;
    constexpr DWORD kReadMask = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                                PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    while (out.size() < maxLen) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<const void*>(cur), &mbi, sizeof(mbi)) == 0) break;
        if (mbi.State != MEM_COMMIT) break;
        if ((mbi.Protect & kReadMask) == 0 || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) break;
        uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (cur >= regionEnd) break;
        size_t chunk = std::min<size_t>(maxLen - out.size(), static_cast<size_t>(regionEnd - cur));
        const char* cp = reinterpret_cast<const char*>(cur);
        for (size_t i = 0; i < chunk; ++i) {
            if (cp[i] == '\0') return out;
            out.push_back(cp[i]);
        }
        cur += chunk;
    }
    return out;
}

// cl_entity_t::model is at +0x0B94 and model_t::name is char[64] at +0x0000 in GoldSrc x86.
std::string GetEntityModelName(int entnum) {
    cl_enginefunc_t* eng = g_ctx.engfuncs.load(std::memory_order_acquire);
    if (entnum <= 0 || !eng || !eng->GetEntityByIndex) return {};
    const void* ent = eng->GetEntityByIndex(entnum);
    if (!ent) return {};
    const uint8_t* entBytes = static_cast<const uint8_t*>(ent);
    if (!IsReadablePtr(entBytes + 0x0B94, sizeof(const char*))) return {};
    const char* mdl = *reinterpret_cast<const char* const*>(entBytes + 0x0B94);
    if (!mdl) return {};
    std::string name = ReadSafeCString(mdl, 64);
    if (name.empty()) return {};
    return subs::Config::Lower(name);
}

void ApplySpecialistTagFromModel(core::ActiveCaption& cap, std::string_view mdl, bool isRu) {
    if (mdl.empty() || cap.cat != subs::RoleCat::NPC) return;
    if (!cap.text.starts_with(L"[HECU]")) return;
    if (mdl.contains("medic")) {
        cap.text.replace(0, 6, isRu ? L"[\u041C\u0435\u0434\u0438\u043A]" : L"[Medic]");
    } else if (mdl.contains("torch")) {
        cap.text.replace(0, 6, isRu ? L"[\u0418\u043D\u0436\u0435\u043D\u0435\u0440]" : L"[Engineer]");
    }
}
} // namespace

uint32_t ComputeCaptionDurationMs(uint32_t rawMs, const std::string& utf8Text) {
    if (rawMs > 0) {
        return std::clamp<uint32_t>(rawMs, 1400, 90000);
    }
    uint32_t chars = 0;
    for (size_t i = 0; i < utf8Text.size(); ) {
        unsigned char c = static_cast<unsigned char>(utf8Text[i]);
        if ((c & 0x80) == 0) i += 1;
        else if ((c & 0xE0) == 0xC0) i += 2;
        else if ((c & 0xF0) == 0xE0) i += 3;
        else i += 4;
        chars++;
    }
    return std::clamp<uint32_t>(chars * 50, 300, 4800) + 1000;
}

// Matches GoldSrc hw.dll SND_Spatialize linear attenuation (sound_nominal_clip_dist = 1000.0f).
float ComputePerceivedVolume(float fvol, float dist, float attenuation) noexcept {
    if (fvol <= 0.0f) return 0.0f;
    if (attenuation <= 0.01f || dist <= 0.0f) return fvol;
    float scale = std::clamp(1.0f - dist * (attenuation / 1000.0f), 0.0f, 1.0f);
    return fvol * scale;
}

float ComputeAudibleMaxDist(float fvol, float minVol, float attenuation) noexcept {
    if (attenuation <= 0.01f || fvol <= 0.0f) return 1e9f;
    if (fvol <= minVol) return 0.0f;
    float ratio = std::clamp(minVol / fvol, 0.0f, 1.0f);
    return (1.0f - ratio) * (1000.0f / attenuation);
}

uint32_t ProbeWavDurationMs(const char* rawSfxName) {
    cl_enginefunc_t* eng = g_ctx.engfuncs.load(std::memory_order_acquire);
    if (!rawSfxName || !*rawSfxName || rawSfxName[0] == '!') return 0;
    if (!eng || !eng->COM_LoadFile || !eng->COM_FreeFile) return 0;

    std::string key = subs::Database::NormalizeKey(rawSfxName);
    if (key.empty()) return 0;

    auto& st = g_ctx.captions;
    {
        AcquireSRWLockShared(&st.lock);
        auto it = st.wavDurationCache.find(key);
        if (it != st.wavDurationCache.end()) {
            uint32_t cached = it->second;
            ReleaseSRWLockShared(&st.lock);
            return cached;
        }
        ReleaseSRWLockShared(&st.lock);
    }

    std::string_view rel(rawSfxName);
    while (!rel.empty() && (rel.front() == '*' || rel.front() == '#' || rel.front() == '/' || rel.front() == '\\')) {
        rel.remove_prefix(1);
    }
    std::string vfsPath = "sound/";
    if (rel.size() >= 6 && _strnicmp(rel.data(), "sound/", 6) == 0) {
        vfsPath.assign(rel);
    } else if (rel.size() >= 6 && _strnicmp(rel.data(), "sound\\", 6) == 0) {
        vfsPath.assign(rel);
    } else {
        vfsPath.append(rel);
    }
    for (char& ch : vfsPath) {
        if (ch == '\\') ch = '/';
    }

    uint32_t durMs = 0;
    int len = 0;
    if (uint8_t* buf = eng->COM_LoadFile(vfsPath.c_str(), 5, &len)) {
        if (len >= 44 && std::memcmp(buf, "RIFF", 4) == 0 && std::memcmp(buf + 8, "WAVE", 4) == 0) {
            uint32_t avgBytesPerSec = 0;
            uint32_t dataBytes = 0;
            int pos = 12;
            while (pos + 8 <= len) {
                uint32_t chunkSize = 0;
                std::memcpy(&chunkSize, buf + pos + 4, 4);
                if (std::memcmp(buf + pos, "fmt ", 4) == 0 && chunkSize >= 12 && pos + 8 + 12 <= len) {
                    std::memcpy(&avgBytesPerSec, buf + pos + 8 + 8, 4);
                } else if (std::memcmp(buf + pos, "data", 4) == 0) {
                    uint32_t avail = static_cast<uint32_t>(len - (pos + 8));
                    dataBytes = std::min(chunkSize, avail);
                }
                if (chunkSize > static_cast<uint32_t>(len - (pos + 8))) break;
                int adv = 8 + static_cast<int>(chunkSize) + static_cast<int>(chunkSize & 1u);
                if (adv < 8 || pos > len - adv) break;
                pos += adv;
            }
            if (avgBytesPerSec > 0 && dataBytes > 0) {
                uint64_t ms = (static_cast<uint64_t>(dataBytes) * 1000ULL) / avgBytesPerSec + 350ULL;
                durMs = static_cast<uint32_t>(std::clamp<uint64_t>(ms, 1400ULL, 90000ULL));
            }
        }
        eng->COM_FreeFile(buf);
    }

    AcquireSRWLockExclusive(&st.lock);
    st.wavDurationCache.emplace(std::move(key), durMs);
    ReleaseSRWLockExclusive(&st.lock);
    return durMs;
}

// Returns an audibility multiplier from line-of-sight occlusion:
// 1.0 = clear sightline, 0.70 = behind glass, 0.35 = behind solid wall/corner.
float ComputeOcclusionFactor(const float* origin) {
    cl_enginefunc_t* eng = g_ctx.engfuncs.load(std::memory_order_acquire);
    if (!eng || !eng->pEventAPI ||
        !eng->pEventAPI->EV_PlayerTrace || !g_ctx.hasViewOrg.load(std::memory_order_acquire)) {
        return 1.0f;
    }
    float viewSnap[3] = {0.0f, 0.0f, 0.0f};
    AcquireSRWLockShared(&g_ctx.viewLock);
    viewSnap[0] = g_ctx.viewOrg[0];
    viewSnap[1] = g_ctx.viewOrg[1];
    viewSnap[2] = g_ctx.viewOrg[2];
    ReleaseSRWLockShared(&g_ctx.viewLock);

    event_api_t* ev = eng->pEventAPI;
    bool hasPM = (ev->EV_PushPMStates && ev->EV_PopPMStates && ev->EV_SetTraceHull);
    if (hasPM) {
        ev->EV_PushPMStates();
        ev->EV_SetTraceHull(2);
    }

    auto probePass = [&](int flags, float& bestFrac) -> bool {
        if (TraceHeightClear(ev, viewSnap, origin, 48.0f, flags, bestFrac)) return true;
        if (TraceHeightClear(ev, viewSnap, origin, 16.0f, flags, bestFrac)) return true;
        return false;
    };

    float factor = 0.35f;
    float bestFrac = 0.0f;
    if (probePass(0x00000001 /* PM_STUDIO_IGNORE */, bestFrac)) {
        factor = 1.0f;
    } else if (probePass(0x00000005 /* PM_STUDIO_IGNORE | PM_GLASS_IGNORE */, bestFrac)) {
        factor = 0.70f;
    }

    if (hasPM) ev->EV_PopPMStates();
    return factor;
}

void HandleSound(int entnum, int entchannel, bool isStatic, sfx_t* sfx, float* origin,
                 float fvol, float attenuation, int flags) {
    if (!g_ctx.clientHooked.load(std::memory_order_acquire)) {
        if (HMODULE cl = GetModuleHandleW(L"client.dll")) TryHookClient(cl);
    }
    if (!sfx || reinterpret_cast<uintptr_t>(sfx) < 0x10000) return;

    auto& st = g_ctx.captions;

    const bool exclusiveChan = !isStatic && entnum > 0 &&
                               entchannel != kChanAuto && entchannel != kChanStatic;

    if (flags & kSndStop) {
        std::string stopNorm = sfx->name[0] ? subs::Database::NormalizeKey(sfx->name) : std::string();
        size_t dropped = 0;
        AcquireSRWLockExclusive(&st.lock);
        if (exclusiveChan) {
            dropped = st.DropForChannelLocked(entnum, entchannel, nullptr, true);
        } else if (!stopNorm.empty()) {
            dropped = st.DropForChannelLocked(entnum, entchannel, &stopNorm, true);
        }
        ReleaseSRWLockExclusive(&st.lock);
        if (dropped > 0) {
            core::LogMsg("[sfx-stop] ent=%d ch=%d raw='%s' dropped=%zu", entnum, entchannel, sfx->name, dropped);
        }
        return;
    }
    if (flags & (kSndChangeVol | kSndChangePitch)) return;
    if (!sfx->name[0]) return;

    AcquireSRWLockShared(&st.lock);
    std::string norm;
    const subs::SubtitleEntry* entry = st.db.FindSubtitle(sfx->name, norm);
    if (!entry) {
        bool logMiss = st.cfg.debug_log && !norm.empty() &&
                       (sfx->name[0] == '!' || norm.starts_with("scientist/") ||
                        norm.starts_with("barney/") || norm.starts_with("hgrunt/") ||
                        norm.starts_with("fgrunt/") || norm.starts_with("otis/") ||
                        norm.starts_with("rosenberg/") || norm.starts_with("gman/") ||
                        norm.starts_with("fvox/") || norm.starts_with("vox/") ||
                        norm.starts_with("holo/") || norm.starts_with("ops/") ||
                        norm.starts_with("drill/") || norm.starts_with("intro/") ||
                        norm.starts_with("radio/"));
        ReleaseSRWLockShared(&st.lock);
        {
            AcquireSRWLockExclusive(&st.lock);
            st.PushAudioLogLocked({
                sfx->name, norm, "", core::AudioLogStatus::Missed,
                subs::RoleCat::NPC, 0.0f, fvol, 1.0f, 0, GetTickCount64()
            });
            bool first = logMiss && st.loggedMissingSounds.insert(norm).second;
            ReleaseSRWLockExclusive(&st.lock);
            if (first) {
                core::LogMsg("[sfx-miss] raw='%s' norm='%s'", sfx->name, norm.c_str());
            }
        }
        return;
    }
    auto [color, cat] = st.cfg.Classify(norm, entry->text);
    bool isSfx = core::IsSfxCat(cat);
    bool subsEnabled = st.cfg.enable_subtitles;
    bool catEnabled = st.cfg.IsCategoryEnabled(cat);
    float minVol = isSfx ? st.cfg.sfx_min_volume : st.cfg.min_volume;
    bool useAttnCutoff = st.cfg.use_attenuation_cutoff;
    float maxDist = isSfx ? st.cfg.sfx_max_distance : st.cfg.max_distance;
    float noOccMaxDist = st.cfg.no_occlusion_max_distance;
    bool checkOcc = st.cfg.check_occlusion;
    uint32_t durMs = ComputeCaptionDurationMs(entry->duration_ms, entry->text);
    bool autoWavTiming = st.cfg.auto_wav_timing;
    if (isSfx) durMs = std::clamp(durMs, 1100u, 2200u);
    std::string utf8Text = entry->text;
    std::wstring wtext = core::Utf8ToWide(utf8Text);
    int sfxCooldownMs = st.cfg.sfx_cooldown_ms;
    int maxSfxCaps = st.cfg.max_sfx_captions;
    bool isNoOcc = st.cfg.IsNoOcclusionPrefix(norm);
    ReleaseSRWLockShared(&st.lock);

    auto recordSkip = [&](const char* reason, float d, float pvol, float occ) {
        AcquireSRWLockExclusive(&st.lock);
        st.PushAudioLogLocked({
            sfx->name, norm, reason, core::AudioLogStatus::Skipped,
            cat, d, pvol, occ, durMs, GetTickCount64()
        });
        ReleaseSRWLockExclusive(&st.lock);
    };

    if (autoWavTiming && !isSfx) {
        if (uint32_t wavMs = ProbeWavDurationMs(sfx->name); wavMs > 0) {
            durMs = wavMs;
        }
    }

    if (!subsEnabled || !catEnabled || fvol < minVol || wtext.empty()) {
        recordSkip(!subsEnabled ? "disabled" : (!catEnabled ? "category_off" : "low_vol"), 0.0f, fvol, 1.0f);
        core::LogMsg("[sfx-skip] filtered raw='%s' norm='%s' cat=%d vol=%.2f",
                     sfx->name, norm.c_str(), static_cast<int>(cat), fvol);
        return;
    }

    bool hasView = g_ctx.hasViewOrg.load(std::memory_order_acquire);
    float viewSnap[3] = {0.0f, 0.0f, 0.0f};
    if (hasView) {
        AcquireSRWLockShared(&g_ctx.viewLock);
        viewSnap[0] = g_ctx.viewOrg[0];
        viewSnap[1] = g_ctx.viewOrg[1];
        viewSnap[2] = g_ctx.viewOrg[2];
        ReleaseSRWLockShared(&g_ctx.viewLock);
    }

    bool originZero = (!origin || (origin[0] == 0.0f && origin[1] == 0.0f && origin[2] == 0.0f));
    bool ambientSpecial = (norm.starts_with("tride/") ||
                           norm.starts_with("nihilanth/") ||
                           norm.starts_with("sc_dis") ||
                           norm.starts_with("scientist/c1a0_sci_dis") ||
                           norm.starts_with("intro/") ||
                           norm.starts_with("intro_") ||
                           norm.starts_with("fgrunt/intro_") ||
                           norm.starts_with("misc/broken_tram") ||
                           norm.starts_with("radio/") ||
                           norm.starts_with("rd_") ||
                           norm.starts_with("of7a0_gm") ||
                           norm.starts_with("gman/of7a0_gm"));
    bool isGlobal = (cat == subs::RoleCat::HEV) ||
                    (cat == subs::RoleCat::VOX && (fvol >= 0.8f || attenuation <= 0.8f)) ||
                    (attenuation <= 0.01f) ||
                    originZero || !hasView || ambientSpecial;

    bool isHgrunt = (norm.starts_with("hg_") || norm.starts_with("hgrunt/") ||
                     norm.starts_with("fg_") || norm.starts_with("fgrunt/") ||
                     norm.starts_with("tg_") || norm.starts_with("mg_") ||
                     norm.starts_with("bo_") || norm.starts_with("ops/"));
    float effMaxDist = isHgrunt ? std::max(maxDist, 1100.0f)
                     : (isNoOcc ? std::max(maxDist, noOccMaxDist) : maxDist);

    float dist = 0.0f;
    float occFactor = 1.0f;
    float perceivedVol = fvol;
    if (!isGlobal && origin && hasView) {
        float dx = origin[0] - viewSnap[0];
        float dy = origin[1] - viewSnap[1];
        float dz = origin[2] - viewSnap[2];
        dist = std::sqrt(dx * dx + dy * dy + dz * dz);

        bool shouldCheckOcc = checkOcc && !isNoOcc && !(isHgrunt && dist <= 750.0f);
        if (shouldCheckOcc) {
            occFactor = ComputeOcclusionFactor(origin);
        }

        if (useAttnCutoff) {
            // Primary filter: perceived volume (distance attenuation * occlusion factor).
            float ceilingDist = isNoOcc ? std::max(effMaxDist, noOccMaxDist) : std::max(effMaxDist, 1400.0f);
            if (dist > ceilingDist) {
                recordSkip("too_far", dist, perceivedVol, occFactor);
                core::LogMsg("[sfx-skip] too_far raw='%s' norm='%s' dist=%.0f max=%.0f atten=%.2f",
                             sfx->name, norm.c_str(), dist, ceilingDist, attenuation);
                return;
            }
            perceivedVol = ComputePerceivedVolume(fvol, dist, attenuation);
            if (!isNoOcc) {
                perceivedVol *= occFactor;
            }
            if (!isNoOcc && perceivedVol < minVol) {
                recordSkip("too_quiet", dist, perceivedVol, occFactor);
                core::LogMsg("[sfx-skip] too_quiet raw='%s' norm='%s' dist=%.0f vol=%.2f occ=%.2f pvol=%.2f min=%.2f atten=%.2f",
                             sfx->name, norm.c_str(), dist, fvol, occFactor, perceivedVol, minVol, attenuation);
                return;
            }
        } else {
            if (dist > effMaxDist) {
                recordSkip("too_far", dist, perceivedVol, occFactor);
                core::LogMsg("[sfx-skip] too_far raw='%s' norm='%s' dist=%.0f max=%.0f atten=%.2f",
                             sfx->name, norm.c_str(), dist, effMaxDist, attenuation);
                return;
            }
            if (shouldCheckOcc && occFactor < 0.5f) {
                recordSkip("occluded", dist, perceivedVol, occFactor);
                core::LogMsg("[sfx-skip] occluded raw='%s' norm='%s' dist=%.0f atten=%.2f",
                             sfx->name, norm.c_str(), dist, attenuation);
                return;
            }
        }
    }

    // Query entity model BEFORE taking exclusive st.lock (avoids engine/VirtualQuery calls under lock).
    std::string entityModel;
    if (cat == subs::RoleCat::NPC && wtext.starts_with(L"[HECU]")) {
        entityModel = GetEntityModelName(entnum);
    }

    AcquireSRWLockExclusive(&st.lock);
    const ULONGLONG nowMs = st.gameMs;
    if (isSfx) {
        std::string grp = st.SfxGroupKey(norm);
        if (auto it = st.sfxCooldowns.find(grp); it != st.sfxCooldowns.end() &&
            nowMs >= it->second && (nowMs - it->second) < static_cast<ULONGLONG>(sfxCooldownMs)) {
            ReleaseSRWLockExclusive(&st.lock);
            return;
        }
        st.sfxCooldowns[grp] = nowMs;
        int sfxCount = 0;
        for (const auto& c : st.captions) {
            if (core::IsSfxCat(c.cat)) ++sfxCount;
        }
        while (sfxCount >= maxSfxCaps) {
            auto it = std::find_if(st.captions.begin(), st.captions.end(),
                                   [](const core::ActiveCaption& c) { return core::IsSfxCat(c.cat); });
            if (it == st.captions.end()) break;
            st.captions.erase(it);
            --sfxCount;
        }
    } else if (st.lastCapKey == norm && nowMs >= st.lastCapMs && (nowMs - st.lastCapMs) < 1500) {
        ReleaseSRWLockExclusive(&st.lock);
        return;
    } else if (!isGlobal && (norm.starts_with("hg_taunt") || norm.starts_with("hg_alert") ||
                             norm.starts_with("hg_cover") || norm.starts_with("hg_charge") ||
                             norm.starts_with("hg_clear") || norm.starts_with("hg_check") ||
                             norm.starts_with("hg_quest") || norm.starts_with("hg_shot") ||
                             norm.starts_with("fg_taunt") || norm.starts_with("fg_alert") ||
                             norm.starts_with("fg_cover") || norm.starts_with("fg_charge") ||
                             norm.starts_with("fg_shot"))) {
        if (auto it = st.sfxCooldowns.find("combat_bark"); it != st.sfxCooldowns.end() &&
            nowMs >= it->second && (nowMs - it->second) < 2200) {
            ReleaseSRWLockExclusive(&st.lock);
            return;
        }
        st.sfxCooldowns["combat_bark"] = nowMs;
    }
    if (exclusiveChan && cat != subs::RoleCat::HEV && !isSfx) {
        st.DropForChannelLocked(entnum, entchannel, nullptr);
    }
    std::erase_if(st.captions, [&](const core::ActiveCaption& c) { return c.key == norm; });
    st.lastCapKey = norm;
    st.lastCapMs = nowMs;
    if (cat == subs::RoleCat::HEV) {
        g_ctx.hev.NoteNativeHevLocked(nowMs, durMs);
    }
    core::ActiveCaption cap;
    cap.text = std::move(wtext);
    cap.color = color;
    cap.cat = cat;
    cap.start_ms = nowMs;
    cap.expire_ms = nowMs + durMs;
    cap.key = norm;
    cap.entnum = entnum;
    cap.channel = entchannel;
    ApplySpecialistTagFromModel(cap, entityModel, st.cfg.language == "ru");
    if (!isGlobal && !isNoOcc && origin && !originZero) {
        cap.hasOrigin = true;
        cap.origin[0] = origin[0];
        cap.origin[1] = origin[1];
        cap.origin[2] = origin[2];
        if (useAttnCutoff && attenuation > 0.01f) {
            float audibleDist = ComputeAudibleMaxDist(fvol * occFactor, minVol, attenuation);
            float ceilingDist = std::max(effMaxDist, 1400.0f);
            cap.fadeDist = std::clamp(audibleDist, 150.0f, ceilingDist) * 1.25f;
        } else {
            cap.fadeDist = effMaxDist * 1.35f;
        }
    }
    st.captions.push_back(std::move(cap));
    while (st.captions.size() > 16) st.captions.pop_front();
    st.PushAudioLogLocked({
        sfx->name, norm, std::move(utf8Text), core::AudioLogStatus::Matched,
        cat, dist, perceivedVol, occFactor, durMs, GetTickCount64()
    });
    ReleaseSRWLockExclusive(&st.lock);
    core::LogMsg("[sfx-ok] raw='%s' norm='%s' ent=%d ch=%d global=%d dist=%.0f vol=%.2f occ=%.2f pvol=%.2f atten=%.2f dur=%ums",
                 sfx->name, norm.c_str(), entnum, entchannel, static_cast<int>(isGlobal),
                 dist, fvol, occFactor, perceivedVol, attenuation, durMs);
}

void __cdecl Hook_S_StartDynamicSound(int entnum, int entchannel, sfx_t* sfx, float* origin,
                                      float fvol, float attenuation, int flags, int pitch) {
    auto orig = LoadFn<FnStartSound>(g_ctx.origDynSound);
    if (!IsShuttingDown()) {
        HandleSound(entnum, entchannel, false, sfx, origin, fvol, attenuation, flags);
    }
    if (orig) orig(entnum, entchannel, sfx, origin, fvol, attenuation, flags, pitch);
}

void __cdecl Hook_S_StartStaticSound(int entnum, int entchannel, sfx_t* sfx, float* origin,
                                     float fvol, float attenuation, int flags, int pitch) {
    auto orig = LoadFn<FnStartSound>(g_ctx.origStatSound);
    if (!IsShuttingDown()) {
        HandleSound(entnum, entchannel, true, sfx, origin, fvol, attenuation, flags);
    }
    if (orig) orig(entnum, entchannel, sfx, origin, fvol, attenuation, flags, pitch);
}

client_textmessage_t* __cdecl Hook_TextMessageGet(const char* pName) {
    auto origFn = LoadFn<FnTextMsgGet>(g_ctx.origTextMsgGet);
    client_textmessage_t* orig = origFn ? origFn(pName) : nullptr;
    if (IsShuttingDown() || !orig || !pName || !pName[0]) return orig;

    std::string key = subs::Database::UpperTrimTitleKey(pName);

    auto& st = g_ctx.captions;
    AcquireSRWLockExclusive(&st.lock);
    auto it = st.db.titles.find(key);
    if (it == st.db.titles.end()) {
        ReleaseSRWLockExclusive(&st.lock);
        return orig;
    }

    std::wstring wtxt = core::Utf8ToWide(it->second);
    if (wtxt.empty()) {
        ReleaseSRWLockExclusive(&st.lock);
        return orig;
    }

    core::ActiveTitle at;
    at.key = key;
    at.text = std::move(wtxt);
    at.x = orig->x;
    at.y = orig->y;
    at.r = orig->r1;
    at.g = orig->g1;
    at.b = orig->b1;
    at.start_ms = st.gameMs;

    double fin = std::max(0.2, static_cast<double>(orig->fadein)) * 1000.0;
    double fout = std::max(0.2, static_cast<double>(orig->fadeout)) * 1000.0;
    double hold = std::max(1.5, static_cast<double>(orig->holdtime)) * 1000.0;
    if (orig->effect == 2) {
        double typeMs = static_cast<double>(at.text.size()) * std::max(0.005, static_cast<double>(orig->fadein)) * 1000.0;
        fin = std::clamp(typeMs, 250.0, 2500.0);
    }
    at.fadein_ms = static_cast<ULONGLONG>(fin);
    at.hold_ms = static_cast<ULONGLONG>(hold);
    at.fadeout_ms = static_cast<ULONGLONG>(fout);

    std::erase_if(st.activeTitles, [&](const core::ActiveTitle& existing) {
        if (existing.key == key) return true;
        return std::fabs(existing.x - at.x) < 0.01f &&
               std::fabs(existing.y - at.y) < 0.01f;
    });
    st.activeTitles.push_back(std::move(at));
    if (st.activeTitles.size() > 8) st.activeTitles.erase(st.activeTitles.begin());

    // Immutable zero-alpha empty message; GoldSrc only reads fields from this pointer.
    static const client_textmessage_t kSuppressedTitle = {
        0,                  // effect
        0, 0, 0, 0,         // r1, g1, b1, a1
        0, 0, 0, 0,         // r2, g2, b2, a2
        -1.0f, -1.0f,       // x, y
        0.0f, 0.0f,         // fadein, fadeout
        0.0f, 0.0f,         // holdtime, fxtime
        "",                 // pName
        ""                  // pMessage
    };

    ReleaseSRWLockExclusive(&st.lock);
    return const_cast<client_textmessage_t*>(&kSuppressedTitle);
}

} // namespace goldsrc
