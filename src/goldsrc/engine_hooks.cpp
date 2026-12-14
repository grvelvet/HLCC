#include "goldsrc/engine_hooks.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

#include "core/log.hpp"
#include "goldsrc/hook_x86.hpp"
#include "goldsrc/sound_handler.hpp"

namespace goldsrc {

// Intentionally immortal heap allocation so static destructors never race with
// still-installed engine/OS hooks during process teardown.
EngineContext& g_ctx = *new EngineContext();

namespace {

std::atomic<bool> g_shuttingDown{false};
SRWLOCK g_hookLock = SRWLOCK_INIT;

struct HookGuard {
    HookGuard() { AcquireSRWLockExclusive(&g_hookLock); }
    ~HookGuard() { ReleaseSRWLockExclusive(&g_hookLock); }
};

INIT_ONCE g_modDataOnce = INIT_ONCE_STATIC_INIT;

BOOL CALLBACK LoadModDataOnce(PINIT_ONCE, PVOID, PVOID*) {
    auto& st = g_ctx.captions;
    AcquireSRWLockShared(&st.lock);
    std::string iniPath = st.iniPath;
    ReleaseSRWLockShared(&st.lock);

    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!iniPath.empty() &&
        GetFileAttributesExW(core::PathFromUtf8(iniPath).c_str(), GetFileExInfoStandard, &fad)) {
        AcquireSRWLockExclusive(&st.lock);
        st.iniMtime = fad.ftLastWriteTime;
        ReleaseSRWLockExclusive(&st.lock);
    }
    st.ReloadAllFromDisk(true);
    return TRUE;
}

void EnsureModDataLoaded() {
    InitOnceExecuteOnce(&g_modDataOnce, LoadModDataOnce, nullptr, nullptr);
}

void __cdecl Cmd_SubtitlesReload() {
    if (IsShuttingDown()) return;
    EnsureModDataLoaded();
    cl_enginefunc_t* eng = g_ctx.engfuncs.load(std::memory_order_acquire);
    if (eng && eng->pfnGetGameDirectory) {
        const char* gd = eng->pfnGetGameDirectory();
        if (gd && *gd) {
            AcquireSRWLockExclusive(&g_ctx.captions.lock);
            g_ctx.captions.activeGameDir = gd;
            ReleaseSRWLockExclusive(&g_ctx.captions.lock);
        }
    }
    {
        AcquireSRWLockExclusive(&g_ctx.captions.lock);
        g_ctx.captions.consoleStyleOverride.reset();
        g_ctx.captions.consoleModeOverride.reset();
        g_ctx.captions.consoleDebugOverride.reset();
        ReleaseSRWLockExclusive(&g_ctx.captions.lock);
    }
    g_ctx.captions.ReloadAllFromDisk(true);
    if (eng && eng->Con_Printf) {
        AcquireSRWLockShared(&g_ctx.captions.lock);
        std::string gdCopy = g_ctx.captions.activeGameDir;
        unsigned subCount = static_cast<unsigned>(g_ctx.captions.db.subtitles.size());
        unsigned titleCount = static_cast<unsigned>(g_ctx.captions.db.titles.size());
        ReleaseSRWLockShared(&g_ctx.captions.lock);
        eng->Con_Printf("[Subtitles] Reloaded (%s): %u captions, %u titles.\n",
                        gdCopy.c_str(), subCount, titleCount);
    }
}

void __cdecl Cmd_SubtitlesClear() {
    if (IsShuttingDown()) return;
    AcquireSRWLockExclusive(&g_ctx.captions.lock);
    g_ctx.ClearAllBuffersLocked();
    ReleaseSRWLockExclusive(&g_ctx.captions.lock);
}

void __cdecl Cmd_HevVoice() {
    if (IsShuttingDown()) return;
    g_ctx.hev.ToggleVoice(g_ctx.engfuncs.load(std::memory_order_acquire));
}

std::string ReadCmdArg1() {
    cl_enginefunc_t* eng = g_ctx.engfuncs.load(std::memory_order_acquire);
    if (eng && eng->Cmd_Argc && eng->Cmd_Argv && eng->Cmd_Argc() >= 2) {
        if (const char* arg = eng->Cmd_Argv(1)) {
            return subs::Config::Lower(subs::Config::TrimView(arg));
        }
    }
    return {};
}

void __cdecl Cmd_SubtitlesStyle() {
    if (IsShuttingDown()) return;
    cl_enginefunc_t* eng = g_ctx.engfuncs.load(std::memory_order_acquire);
    std::string arg = ReadCmdArg1();
    auto& st = g_ctx.captions;
    AcquireSRWLockExclusive(&st.lock);
    if (arg.empty()) {
        st.cfg.style = (st.cfg.style == "hl2") ? "default" : "hl2";
    } else if (arg == "hl2" || arg == "default") {
        st.cfg.ApplySettingKey("style", arg);
    } else {
        std::string cur = st.cfg.style;
        ReleaseSRWLockExclusive(&st.lock);
        if (eng && eng->Con_Printf) {
            eng->Con_Printf("[Subtitles] Usage: subtitles_style [default|hl2] (current: %s)\n", cur.c_str());
        }
        return;
    }
    st.consoleStyleOverride = st.cfg.style;
    for (auto& c : st.captions) {
        c.pages.clear();
        c.cachedWrapW = 0;
        c.cachedMaxLines = -1;
    }
    std::string cur = st.cfg.style;
    ReleaseSRWLockExclusive(&st.lock);
    if (eng && eng->Con_Printf) {
        eng->Con_Printf("[Subtitles] Style: %s\n", cur.c_str());
    }
}

void __cdecl Cmd_SubtitlesMode() {
    if (IsShuttingDown()) return;
    cl_enginefunc_t* eng = g_ctx.engfuncs.load(std::memory_order_acquire);
    std::string arg = ReadCmdArg1();
    auto& st = g_ctx.captions;
    AcquireSRWLockExclusive(&st.lock);
    if (arg.empty()) {
        st.cfg.captions_mode = (st.cfg.captions_mode == "dialogue") ? "full" : "dialogue";
    } else if (arg == "full" || arg == "dialogue" || arg == "dialog" || arg == "speech" || arg == "speech_only") {
        st.cfg.ApplySettingKey("captions_mode", arg);
    } else {
        std::string cur = st.cfg.captions_mode;
        ReleaseSRWLockExclusive(&st.lock);
        if (eng && eng->Con_Printf) {
            eng->Con_Printf("[Subtitles] Usage: subtitles_mode [full|dialogue] (current: %s)\n", cur.c_str());
        }
        return;
    }
    st.consoleModeOverride = st.cfg.captions_mode;
    if (st.cfg.captions_mode == "dialogue") {
        std::erase_if(st.captions, [](const core::ActiveCaption& c) { return core::IsSfxCat(c.cat); });
    }
    std::string cur = st.cfg.captions_mode;
    ReleaseSRWLockExclusive(&st.lock);
    if (eng && eng->Con_Printf) {
        eng->Con_Printf("[Subtitles] Mode: %s\n", cur.c_str());
    }
}

void __cdecl Cmd_SubtitlesDebug() {
    if (IsShuttingDown()) return;
    cl_enginefunc_t* eng = g_ctx.engfuncs.load(std::memory_order_acquire);
    std::string arg = ReadCmdArg1();
    auto& st = g_ctx.captions;
    AcquireSRWLockExclusive(&st.lock);
    if (arg.empty()) {
        st.cfg.debug_log = !st.cfg.debug_log;
    } else if (arg == "0" || arg == "1" || arg == "off" || arg == "on") {
        st.cfg.debug_log = (arg == "1" || arg == "on");
    } else {
        bool cur = st.cfg.debug_log;
        ReleaseSRWLockExclusive(&st.lock);
        if (eng && eng->Con_Printf) {
            eng->Con_Printf("[Subtitles] Usage: subtitles_debug [0|1] (current: %d)\n", cur ? 1 : 0);
        }
        return;
    }
    st.consoleDebugOverride = st.cfg.debug_log;
    core::SetLogContext(st.cfg.debug_log, st.exeDir);
    bool cur = st.cfg.debug_log;
    ReleaseSRWLockExclusive(&st.lock);
    if (eng && eng->Con_Printf) {
        eng->Con_Printf("[Subtitles] Debug log: %s\n", cur ? "ON" : "OFF");
    }
}

BOOL WINAPI Hook_WglSwapBuffers(HDC hdc) {
    auto orig = LoadFn<FnWglSwapBuffers>(g_ctx.origWglSwapBuffers);
    if (IsShuttingDown()) return orig ? orig(hdc) : TRUE;

    EnsureModDataLoaded();
    int sw = g_ctx.screenW.load(std::memory_order_relaxed);
    int sh = g_ctx.screenH.load(std::memory_order_relaxed);
    if (g_ctx.hudFboCapturedThisFrame.exchange(false, std::memory_order_acq_rel) &&
        sw > 0 && sh > 0 && g_ctx.gl.Load().has_value()) {
        AcquireSRWLockShared(&g_ctx.captions.lock);
        float hudScale = g_ctx.captions.cfg.hud_scale;
        ReleaseSRWLockShared(&g_ctx.captions.lock);
        g_ctx.hudFbo.CompositeScaled(g_ctx.gl, sw, sh, hudScale);
    }
    g_ctx.overlay.Render(g_ctx.gl, g_ctx.captions, sw, sh);
    return orig ? orig(hdc) : TRUE;
}

int __cdecl Hook_HUD_Redraw(float time, int intermission) {
    auto orig = LoadFn<FnHudRedraw>(g_ctx.origHudRedraw);
    if (IsShuttingDown()) return orig ? orig(time, intermission) : 0;

    EnsureModDataLoaded();
    auto& st = g_ctx.captions;
    AcquireSRWLockShared(&st.lock);
    bool cfgFlash = st.cfg.enable_gl_flashlight;
    float cfgHudScale = st.cfg.hud_scale;
    float cfgIntensity = st.cfg.gl_flashlight_intensity;
    bool flashActive = cfgFlash && !st.IsGamePausedLocked(GetTickCount64()) && g_ctx.IsFlashlightActiveLocked();
    ReleaseSRWLockShared(&st.lock);

    int sw = g_ctx.screenW.load(std::memory_order_relaxed);
    int sh = g_ctx.screenH.load(std::memory_order_relaxed);
    if (flashActive && !intermission && sw > 0 && sh > 0 && g_ctx.gl.Load().has_value()) {
        if (HGLRC ctx = g_ctx.gl.wglGetCurrentContext()) {
            g_ctx.glFlashlight.Render(g_ctx.gl, ctx, sw, sh, cfgIntensity);
        }
    }
    g_ctx.prevHealthMaxX = g_ctx.curHealthMaxX;
    g_ctx.prevArmorMinX = g_ctx.curArmorMinX;
    g_ctx.curHealthMaxX = 0;
    g_ctx.curArmorMinX = 100000;

    bool useFbo = !intermission && cfgHudScale > 1.01f &&
                  sw >= 800 && sh >= 600 && g_ctx.gl.Load().has_value();
    bool captured = false;
    if (useFbo) {
        if (HGLRC ctx = g_ctx.gl.wglGetCurrentContext()) {
            captured = g_ctx.hudFbo.BeginCapture(g_ctx.gl, ctx, sw, sh);
        }
    }
    int ret = orig ? orig(time, intermission) : 0;
    if (captured) {
        g_ctx.hudFbo.EndCapture();
        g_ctx.hudFboCapturedThisFrame.store(true, std::memory_order_release);
    }
    st.CheckIniHotReload();

    cl_enginefunc_t* eng = g_ctx.engfuncs.load(std::memory_order_acquire);
    if (!eng || !eng->pfnGetScreenInfo) return ret;

    SCREENINFO si{};
    si.iSize = sizeof(si);
    eng->pfnGetScreenInfo(&si);
    if (si.iWidth <= 0 || si.iHeight <= 0) return ret;

    float curClientTime = (eng->GetClientTime) ? eng->GetClientTime() : time;
    ULONGLONG realNow = GetTickCount64();

    // Snapshot view origin before taking st.lock to keep lock order strictly non-nested.
    bool hasView = g_ctx.hasViewOrg.load(std::memory_order_acquire);
    float viewSnap[3] = {0.0f, 0.0f, 0.0f};
    if (hasView) {
        AcquireSRWLockShared(&g_ctx.viewLock);
        viewSnap[0] = g_ctx.viewOrg[0];
        viewSnap[1] = g_ctx.viewOrg[1];
        viewSnap[2] = g_ctx.viewOrg[2];
        ReleaseSRWLockShared(&g_ctx.viewLock);
    }

    AcquireSRWLockExclusive(&st.lock);
    g_ctx.screenW.store(si.iWidth, std::memory_order_relaxed);
    g_ctx.screenH.store(si.iHeight, std::memory_order_relaxed);
    st.lastHudRedrawRealMs = realNow;
    bool rewound = (curClientTime > 0.0f && curClientTime + 0.01f < st.lastClientTime);
    if (g_ctx.resetRequested || rewound) {
        g_ctx.ClearAllBuffersLocked();
        g_ctx.resetRequested = false;
        st.clockPrevTime = curClientTime;
        st.clockFracMs = 0.0f;
        st.lastTimeAdvanceRealMs = realNow;
    }
    st.lastClientTime = curClientTime;

    if (st.clockPrevTime < 0.0f) {
        st.clockFracMs = 0.0f;
        st.lastTimeAdvanceRealMs = realNow;
    } else {
        float dt = curClientTime - st.clockPrevTime;
        if (dt > 0.0f) {
            st.clockFracMs += std::min(dt, 0.25f) * 1000.0f;
            if (st.clockFracMs >= 1.0f) {
                ULONGLONG wholeMs = static_cast<ULONGLONG>(st.clockFracMs);
                st.gameMs += wholeMs;
                st.clockFracMs -= static_cast<float>(wholeMs);
            }
            st.lastTimeAdvanceRealMs = realNow;
        }
    }
    st.clockPrevTime = curClientTime;
    const ULONGLONG nowMs = st.gameMs;

    if (hasView) {
        for (auto& c : st.captions) {
            if (c.hasOrigin && c.fadeDist > 0.0f && c.expire_ms > nowMs + 250ULL) {
                float dx = c.origin[0] - viewSnap[0];
                float dy = c.origin[1] - viewSnap[1];
                float dz = c.origin[2] - viewSnap[2];
                if (dx * dx + dy * dy + dz * dz > c.fadeDist * c.fadeDist) {
                    c.expire_ms = nowMs + 250ULL;
                }
            }
        }
    }
    std::erase_if(st.captions, [nowMs](const core::ActiveCaption& c) { return c.expire_ms <= nowMs; });
    bool firePowerRestored = g_ctx.hev.ConsumePendingPowerRestoredLocked(nowMs);
    ReleaseSRWLockExclusive(&st.lock);
    if (firePowerRestored) {
        g_ctx.hev.TryTrigger(st, eng, kHevPowerRestored, "!HEV_D00");
    }
    return ret;
}

void __cdecl Hook_V_CalcRefdef(ref_params_t* pparams) {
    auto orig = LoadFn<FnCalcRefdef>(g_ctx.origCalcRefdef);
    if (orig) orig(pparams);
    if (IsShuttingDown() || !pparams) return;

    AcquireSRWLockExclusive(&g_ctx.viewLock);
    g_ctx.viewOrg[0] = pparams->vieworg[0];
    g_ctx.viewOrg[1] = pparams->vieworg[1];
    g_ctx.viewOrg[2] = pparams->vieworg[2];
    g_ctx.viewAngles[0] = pparams->viewangles[0];
    g_ctx.viewAngles[1] = pparams->viewangles[1];
    g_ctx.viewAngles[2] = pparams->viewangles[2];
    ReleaseSRWLockExclusive(&g_ctx.viewLock);
    g_ctx.hasViewOrg.store(true, std::memory_order_release);

    ULONGLONG now = GetTickCount64();
    float dt = (g_ctx.swayLastRealMs > 0 && now > g_ctx.swayLastRealMs)
        ? std::clamp(static_cast<float>(now - g_ctx.swayLastRealMs) * 0.001f, 0.001f, 0.1f)
        : 0.016f;
    g_ctx.swayLastRealMs = now;
    g_ctx.glFlashlight.UpdateSway(pparams->viewangles[0], pparams->viewangles[1], dt);
}

void __cdecl Hook_HUD_Reset() {
    auto orig = LoadFn<FnHudReset>(g_ctx.origHudReset);
    if (!IsShuttingDown()) {
        auto& st = g_ctx.captions;
        AcquireSRWLockExclusive(&st.lock);
        g_ctx.ClearAllBuffersLocked();
        g_ctx.hev.ResetLocked();
        g_ctx.glFlashlight.ResetSway();
        st.clockPrevTime = -1.0f;
        st.clockFracMs = 0.0f;
        st.lastClientTime = 0.0f;
        ReleaseSRWLockExclusive(&st.lock);
        g_ctx.hasViewOrg.store(false, std::memory_order_release);
    }
    if (orig) orig();
}

int __cdecl Hook_MsgFunc_Battery(const char* pszName, int iSize, void* pbuf) {
    auto orig = LoadFn<FnUserMsg>(g_ctx.origMsgBattery);
    if (!IsShuttingDown() && pbuf && iSize > 0) {
        std::span<const std::byte> buf{static_cast<const std::byte*>(pbuf), static_cast<size_t>(iSize)};
        int val = (buf.size() >= 2)
            ? static_cast<int>(static_cast<int16_t>(std::to_integer<uint16_t>(buf[0]) | (std::to_integer<uint16_t>(buf[1]) << 8)))
            : std::to_integer<int>(buf[0]);
        g_ctx.hev.OnBatteryValue(g_ctx.captions, g_ctx.engfuncs.load(std::memory_order_acquire), val);
    }
    return orig ? orig(pszName, iSize, pbuf) : 1;
}

int __cdecl Hook_MsgFunc_Health(const char* pszName, int iSize, void* pbuf) {
    auto orig = LoadFn<FnUserMsg>(g_ctx.origMsgHealth);
    if (!IsShuttingDown() && pbuf && iSize > 0) {
        std::span<const std::byte> buf{static_cast<const std::byte*>(pbuf), static_cast<size_t>(iSize)};
        int hp = std::to_integer<int>(buf[0]);
        g_ctx.hev.OnHealthValue(g_ctx.captions, g_ctx.engfuncs.load(std::memory_order_acquire), hp);
    }
    return orig ? orig(pszName, iSize, pbuf) : 1;
}

int __cdecl Hook_MsgFunc_Damage(const char* pszName, int iSize, void* pbuf) {
    auto orig = LoadFn<FnUserMsg>(g_ctx.origMsgDamage);
    if (!IsShuttingDown() && pbuf && iSize >= 6) {
        std::span<const std::byte> buf{static_cast<const std::byte*>(pbuf), static_cast<size_t>(iSize)};
        int dmgSave = std::to_integer<int>(buf[0]);
        int dmgTake = std::to_integer<int>(buf[1]);
        uint32_t bits = std::to_integer<uint32_t>(buf[2]) |
                        (std::to_integer<uint32_t>(buf[3]) << 8) |
                        (std::to_integer<uint32_t>(buf[4]) << 16) |
                        (std::to_integer<uint32_t>(buf[5]) << 24);
        g_ctx.hev.OnDamageEvent(g_ctx.captions, g_ctx.engfuncs.load(std::memory_order_acquire),
                                dmgSave, dmgTake, bits);
    }
    return orig ? orig(pszName, iSize, pbuf) : 1;
}

int __cdecl Hook_MsgFunc_WeapPickup(const char* pszName, int iSize, void* pbuf) {
    auto orig = LoadFn<FnUserMsg>(g_ctx.origMsgWeapPickup);
    if (!IsShuttingDown() && pbuf && iSize > 0) {
        std::span<const std::byte> buf{static_cast<const std::byte*>(pbuf), static_cast<size_t>(iSize)};
        int id = std::to_integer<int>(buf[0]);
        g_ctx.hev.OnWeapPickup(g_ctx.captions, g_ctx.engfuncs.load(std::memory_order_acquire), id);
    }
    return orig ? orig(pszName, iSize, pbuf) : 1;
}

dlight_t* __cdecl Hook_CL_AllocDlight(int key) {
    auto orig = LoadFn<FnAllocDlight>(g_ctx.origAllocDlight);
    if (IsShuttingDown()) return orig ? orig(key) : &g_ctx.dummyFlashDlight;

    int localIdx = 1;
    cl_enginefunc_t* eng = g_ctx.engfuncs.load(std::memory_order_acquire);
    if (eng && eng->GetLocalPlayer) {
        if (void* lp = eng->GetLocalPlayer()) {
            int idx = *reinterpret_cast<const int*>(lp);
            if (idx > 0 && idx <= 64) localIdx = idx;
        }
    }
    if (key == localIdx) {
        ULONGLONG now = GetTickCount64();
        bool suppressVanilla = false;
        AcquireSRWLockExclusive(&g_ctx.captions.lock);
        if (g_ctx.dlightFlashMs != 0 && now >= g_ctx.dlightFlashMs && (now - g_ctx.dlightFlashMs) < 120) {
            if (g_ctx.dlightFlashStreak < 10) ++g_ctx.dlightFlashStreak;
        } else {
            g_ctx.dlightFlashStreak = 1;
        }
        g_ctx.dlightFlashMs = now;
        suppressVanilla = g_ctx.captions.cfg.enable_gl_flashlight &&
                          g_ctx.captions.cfg.gl_flashlight_hide_vanilla &&
                          !g_ctx.glFlashlight.HasFailed() &&
                          g_ctx.IsFlashlightActiveLocked();
        ReleaseSRWLockExclusive(&g_ctx.captions.lock);
        if (suppressVanilla) {
            std::memset(&g_ctx.dummyFlashDlight, 0, sizeof(g_ctx.dummyFlashDlight));
            return &g_ctx.dummyFlashDlight;
        }
    } else {
        AcquireSRWLockShared(&g_ctx.captions.lock);
        bool msgOn = g_ctx.flashlightMsgOn;
        ReleaseSRWLockShared(&g_ctx.captions.lock);
        if (msgOn) {
            static std::atomic<int> s_loggedOtherKey{-999999};
            if (s_loggedOtherKey.exchange(key, std::memory_order_relaxed) != key) {
                core::LogMsg("[gl-flash] dlight key=%d (localIdx=%d)", key, localIdx);
            }
        }
    }
    return orig ? orig(key) : &g_ctx.dummyFlashDlight;
}

int __cdecl Hook_MsgFunc_Flashlight(const char* pszName, int iSize, void* pbuf) {
    auto orig = LoadFn<FnUserMsg>(g_ctx.origMsgFlashlight);
    if (!IsShuttingDown() && pbuf && iSize >= 1) {
        std::span<const std::byte> buf{static_cast<const std::byte*>(pbuf), static_cast<size_t>(iSize)};
        bool on = (std::to_integer<int>(buf[0]) != 0);
        AcquireSRWLockExclusive(&g_ctx.captions.lock);
        g_ctx.flashlightMsgOn = on;
        if (!on) {
            g_ctx.dlightFlashStreak = 0;
            g_ctx.dlightFlashMs = 0;
        }
        ReleaseSRWLockExclusive(&g_ctx.captions.lock);
    }
    return orig ? orig(pszName, iSize, pbuf) : 1;
}

int __cdecl Hook_SPR_Load(const char* szPicName) {
    auto orig = LoadFn<FnSprLoad>(g_ctx.origSprLoad);
    int h = orig ? orig(szPicName) : 0;
    if (!IsShuttingDown() && h > 0 && szPicName) {
        std::string s = subs::Config::Lower(szPicName);
        bool isHud = (s.contains("640hud") || s.contains("320hud") || s.contains("ctf_hud"));
        AcquireSRWLockExclusive(&g_ctx.sprLock);
        if (isHud) g_ctx.hudSprHandles.insert(h);
        else g_ctx.hudSprHandles.erase(h);
        ReleaseSRWLockExclusive(&g_ctx.sprLock);
    }
    return h;
}

void __cdecl Hook_SPR_Set(int hPic, int r, int g, int b) {
    auto orig = LoadFn<FnSprSet>(g_ctx.origSprSet);
    if (!IsShuttingDown()) {
        AcquireSRWLockShared(&g_ctx.sprLock);
        bool isHud = g_ctx.hudSprHandles.contains(hPic);
        ReleaseSRWLockShared(&g_ctx.sprLock);
        g_ctx.curSprIsHud.store(isHud, std::memory_order_relaxed);
    }
    if (orig) orig(hPic, r, g, b);
}

int CompactHudAdjustX(int x, int y, int approxW, bool isHudElem) {
    if (!isHudElem) return x;
    AcquireSRWLockShared(&g_ctx.captions.lock);
    bool compactArmor = g_ctx.captions.cfg.hud_compact_armor;
    ReleaseSRWLockShared(&g_ctx.captions.lock);
    if (!compactArmor) return x;
    int sw = g_ctx.screenW.load(std::memory_order_relaxed);
    int sh = g_ctx.screenH.load(std::memory_order_relaxed);
    if (sw < 800 || sh <= 0) return x;
    if (y < sh - 80 || x < 0 || x >= sw / 2) return x;

    const int splitX = std::max(130, sw / 8);
    if (x < splitX) {
        g_ctx.curHealthMaxX = std::max(g_ctx.curHealthMaxX, x + approxW);
        return x;
    }
    g_ctx.curArmorMinX = std::min(g_ctx.curArmorMinX, x);
    if (g_ctx.prevHealthMaxX > 0 && g_ctx.prevArmorMinX < sw) {
        int shift = std::max(0, g_ctx.prevArmorMinX - (g_ctx.prevHealthMaxX + 14));
        return std::max(0, x - shift);
    }
    return x;
}

void __cdecl Hook_SPR_Draw(int frame, int x, int y, const void* prc) {
    auto orig = LoadFn<FnSprDraw>(g_ctx.origSprDraw);
    if (!IsShuttingDown()) {
        int sprW = 24;
        if (prc) {
            const int* rc = static_cast<const int*>(prc);
            if (rc[2] > rc[0]) sprW = rc[2] - rc[0];
        }
        x = CompactHudAdjustX(x, y, sprW, g_ctx.curSprIsHud.load(std::memory_order_relaxed));
    }
    if (orig) orig(frame, x, y, prc);
}

void __cdecl Hook_SPR_DrawHoles(int frame, int x, int y, const void* prc) {
    auto orig = LoadFn<FnSprDraw>(g_ctx.origSprDrawHoles);
    if (!IsShuttingDown()) {
        int sprW = 24;
        if (prc) {
            const int* rc = static_cast<const int*>(prc);
            if (rc[2] > rc[0]) sprW = rc[2] - rc[0];
        }
        x = CompactHudAdjustX(x, y, sprW, g_ctx.curSprIsHud.load(std::memory_order_relaxed));
    }
    if (orig) orig(frame, x, y, prc);
}

void __cdecl Hook_SPR_DrawAdditive(int frame, int x, int y, const void* prc) {
    auto orig = LoadFn<FnSprDraw>(g_ctx.origSprDrawAdditive);
    if (!IsShuttingDown()) {
        int sprW = 24;
        if (prc) {
            const int* rc = static_cast<const int*>(prc);
            if (rc[2] > rc[0]) sprW = rc[2] - rc[0];
        }
        x = CompactHudAdjustX(x, y, sprW, g_ctx.curSprIsHud.load(std::memory_order_relaxed));
    }
    if (orig) orig(frame, x, y, prc);
}

void __cdecl Hook_FillRGBA(int x, int y, int width, int height, int r, int g, int b, int a) {
    auto orig = LoadFn<FnFillRgba>(g_ctx.origFillRgba);
    if (IsShuttingDown()) {
        if (orig) orig(x, y, width, height, r, g, b, a);
        return;
    }
    if (width <= 8) x = CompactHudAdjustX(x, y, width, true);
    int sw = g_ctx.screenW.load(std::memory_order_relaxed);
    if (g_ctx.hudFbo.IsCapturing() && (width >= sw / 2 || (width >= 64 && height >= 64))) {
        g_ctx.hudFbo.PauseCapture();
        if (orig) orig(x, y, width, height, r, g, b, a);
        g_ctx.hudFbo.ResumeCapture();
        return;
    }
    if (orig) orig(x, y, width, height, r, g, b, a);
}

void __cdecl Hook_TriBegin(int primitiveCode) {
    auto orig = LoadFn<FnTriBegin>(g_ctx.origTriBegin);
    if (!IsShuttingDown() && g_ctx.hudFbo.IsCapturing()) g_ctx.hudFbo.PauseCapture();
    if (orig) orig(primitiveCode);
}

void __cdecl Hook_TriEnd() {
    auto orig = LoadFn<FnTriEnd>(g_ctx.origTriEnd);
    if (orig) orig();
    if (!IsShuttingDown() && g_ctx.hudFbo.IsCapturing()) g_ctx.hudFbo.ResumeCapture();
}

int __cdecl Hook_DrawCharacter(int x, int y, int number, int r, int g, int b) {
    auto orig = LoadFn<FnDrawChar>(g_ctx.origDrawChar);
    if (IsShuttingDown()) return orig ? orig(x, y, number, r, g, b) : 0;
    int sw = g_ctx.screenW.load(std::memory_order_relaxed);
    bool isRightHudNumber = (sw > 0 && x >= (sw * 88) / 100 && !(r == g && g == b));
    if (g_ctx.hudFbo.IsCapturing() && !isRightHudNumber) {
        g_ctx.hudFbo.PauseCapture();
        int res = orig ? orig(x, y, number, r, g, b) : 0;
        g_ctx.hudFbo.ResumeCapture();
        return res;
    }
    return orig ? orig(x, y, number, r, g, b) : 0;
}

int __cdecl Hook_pfnHookUserMsg(const char* szMsgName, void* pfn) {
    auto orig = LoadFn<FnHookUserMsg>(g_ctx.origHookUserMsg);
    if (!IsShuttingDown() && szMsgName && pfn) {
        auto hookMsg = [&](const char* name, std::atomic<void*>& origSlot, void* detour) -> bool {
            if (std::strcmp(szMsgName, name) == 0 && pfn != detour) {
                origSlot.store(pfn, std::memory_order_release);
                pfn = detour;
                return true;
            }
            return false;
        };
        if (!hookMsg("Battery",    g_ctx.origMsgBattery,    reinterpret_cast<void*>(Hook_MsgFunc_Battery)) &&
            !hookMsg("Health",     g_ctx.origMsgHealth,     reinterpret_cast<void*>(Hook_MsgFunc_Health)) &&
            !hookMsg("Damage",     g_ctx.origMsgDamage,     reinterpret_cast<void*>(Hook_MsgFunc_Damage)) &&
            !hookMsg("WeapPickup", g_ctx.origMsgWeapPickup, reinterpret_cast<void*>(Hook_MsgFunc_WeapPickup))) {
            hookMsg("Flashlight",  g_ctx.origMsgFlashlight, reinterpret_cast<void*>(Hook_MsgFunc_Flashlight));
        }
    }
    return orig ? orig(szMsgName, pfn) : 0;
}

template <typename Fn>
void PatchEngSlot(Fn& slot, std::atomic<void*>& orig, Fn detour) {
    if (slot && slot != detour) {
        void* expected = nullptr;
        orig.compare_exchange_strong(expected, reinterpret_cast<void*>(slot),
                                     std::memory_order_release, std::memory_order_relaxed);
        DWORD oldProt = 0;
        if (VirtualProtect(&slot, sizeof(void*), PAGE_READWRITE, &oldProt)) {
            slot = detour;
            VirtualProtect(&slot, sizeof(void*), oldProt, &oldProt);
        }
    }
}

void HookClientEngfuncs(cl_enginefunc_t* eng, bool inDllMain = false) {
    if (!eng) return;
    cl_enginefunc_t* expectedEng = nullptr;
    g_ctx.engfuncs.compare_exchange_strong(expectedEng, eng,
                                           std::memory_order_release, std::memory_order_relaxed);
    PatchEngSlot(eng->pfnTextMessageGet, g_ctx.origTextMsgGet, Hook_TextMessageGet);
    PatchEngSlot(eng->pfnHookUserMsg,    g_ctx.origHookUserMsg,
                 reinterpret_cast<int(__cdecl*)(const char*, void*)>(Hook_pfnHookUserMsg));
    if (eng->pEfxAPI && eng->pEfxAPI->CL_AllocDlight &&
        !g_ctx.origAllocDlight.load(std::memory_order_acquire)) {
        void* pAlloc = reinterpret_cast<void*>(eng->pEfxAPI->CL_AllocDlight);
        if (void* orig = hook::InstallInlineHook(pAlloc, reinterpret_cast<void*>(Hook_CL_AllocDlight),
                                                 &g_ctx.origAllocDlight)) {
            if (!inDllMain) {
                core::LogMsg("[gl-flash] Hooked CL_AllocDlight at %p -> %p", pAlloc, orig);
            }
        }
    }
    AcquireSRWLockShared(&g_ctx.captions.lock);
    bool hookHudDraws = g_ctx.captions.cfg.hud_compact_armor || g_ctx.captions.cfg.hud_scale > 1.01f;
    ReleaseSRWLockShared(&g_ctx.captions.lock);
    if (hookHudDraws) {
        PatchEngSlot(eng->pfnSPR_Load,         g_ctx.origSprLoad,         Hook_SPR_Load);
        PatchEngSlot(eng->pfnSPR_Set,          g_ctx.origSprSet,          Hook_SPR_Set);
        PatchEngSlot(eng->pfnSPR_Draw,         g_ctx.origSprDraw,         Hook_SPR_Draw);
        PatchEngSlot(eng->pfnSPR_DrawHoles,    g_ctx.origSprDrawHoles,    Hook_SPR_DrawHoles);
        PatchEngSlot(eng->pfnSPR_DrawAdditive, g_ctx.origSprDrawAdditive, Hook_SPR_DrawAdditive);
        PatchEngSlot(eng->pfnFillRGBA,         g_ctx.origFillRgba,        Hook_FillRGBA);
        PatchEngSlot(eng->pfnDrawCharacter,    g_ctx.origDrawChar,        Hook_DrawCharacter);
        if (eng->pTriAPI) {
            PatchEngSlot(eng->pTriAPI->Begin, g_ctx.origTriBegin, Hook_TriBegin);
            PatchEngSlot(eng->pTriAPI->End,   g_ctx.origTriEnd,   Hook_TriEnd);
        }
    }
}

bool IsReadableRange(const void* ptr, size_t bytes) noexcept {
    uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
    if (addr < 0x10000 || addr > UINTPTR_MAX - bytes) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(ptr, &mbi, sizeof(mbi)) == 0 || mbi.State != MEM_COMMIT) return false;
    constexpr DWORD kReadMask = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                                PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if ((mbi.Protect & kReadMask) == 0 || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
    uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return addr + bytes <= regionEnd;
}

bool IsWritableEngfuncsPtr(uintptr_t addr, uintptr_t modBase, uintptr_t modEnd) noexcept {
    if (addr < modBase + 0x1000 || addr > modEnd || (modEnd - addr) < sizeof(cl_enginefunc_t)) {
        return false;
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<const void*>(addr), &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    constexpr DWORD kWriteMask = PAGE_READWRITE | PAGE_WRITECOPY;
    if ((mbi.Protect & kWriteMask) == 0 || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
    uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return addr + sizeof(cl_enginefunc_t) <= regionEnd;
}

cl_enginefunc_t* FindClientEngfuncs(HMODULE cl, void* pInit) {
    if (!cl || !pInit) return nullptr;
    if (!IsReadableRange(cl, sizeof(IMAGE_DOS_HEADER))) return nullptr;
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(cl);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    if (dos->e_lfanew < static_cast<LONG>(sizeof(IMAGE_DOS_HEADER)) || dos->e_lfanew > 0x100000) {
        return nullptr;
    }
    const uint8_t* modBytes = reinterpret_cast<const uint8_t*>(cl);
    if (!IsReadableRange(modBytes + dos->e_lfanew, sizeof(IMAGE_NT_HEADERS))) return nullptr;
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(modBytes + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;

    uintptr_t base = reinterpret_cast<uintptr_t>(cl);
    uintptr_t end  = base + nt->OptionalHeader.SizeOfImage;
    uintptr_t pAddr = reinterpret_cast<uintptr_t>(pInit);
    if (pAddr < base || pAddr >= end) return nullptr;

    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(pInit, &mbi, sizeof(mbi)) == 0 || mbi.State != MEM_COMMIT) return nullptr;
    uintptr_t regEnd = std::min<uintptr_t>(end, reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize);
    if (pAddr >= regEnd) return nullptr;

    size_t maxScan = std::min<size_t>(160, static_cast<size_t>(regEnd - pAddr));
    std::span<const uint8_t> code{static_cast<const uint8_t*>(pInit), maxScan};

    // Pass 1: instruction-aligned scan for `mov edi, imm32; rep movsd` (BF <addr> F3 A5).
    size_t off = 0;
    while (off < std::min<size_t>(code.size(), 64)) {
        size_t len = hook::InsnLen32(code.subspan(off));
        if (len == 0 || off + len > code.size()) break;
        if (len == 5 && code[off] == 0xBF && off + 6 < code.size() &&
            code[off + 5] == 0xF3 && code[off + 6] == 0xA5) {
            uintptr_t addr = hook::ReadUnaligned<uintptr_t>(code.subspan(off + 1, sizeof(uintptr_t)));
            if (IsWritableEngfuncsPtr(addr, base, end)) {
                return reinterpret_cast<cl_enginefunc_t*>(addr);
            }
        }
        off += len;
    }

    // Pass 2: instruction-aligned scan for `push imm32` or `mov reg, imm32` pointing to writable gEngfuncs.
    off = 0;
    while (off < code.size()) {
        size_t len = hook::InsnLen32(code.subspan(off));
        if (len == 0 || off + len > code.size()) break;
        uint8_t op = code[off];
        if (len == 5 && (op == 0x68 || (op >= 0xB8 && op <= 0xBF))) {
            uintptr_t addr = hook::ReadUnaligned<uintptr_t>(code.subspan(off + 1, sizeof(uintptr_t)));
            if (IsWritableEngfuncsPtr(addr, base, end)) {
                auto* cand = reinterpret_cast<cl_enginefunc_t*>(addr);
                if (cand->pfnGetScreenInfo && cand->pfnHookUserMsg && cand->pfnGetGameDirectory) {
                    return cand;
                }
            }
        }
        off += len;
    }
    return nullptr;
}

int __cdecl Hook_Initialize(cl_enginefunc_t* pEnginefuncs, int iVersion) {
    auto orig = LoadFn<FnInitialize>(g_ctx.origInitialize);
    if (IsShuttingDown()) return orig ? orig(pEnginefuncs, iVersion) : 0;

    EnsureModDataLoaded();
    if (pEnginefuncs && pEnginefuncs->pfnGetGameDirectory) {
        const char* gd = pEnginefuncs->pfnGetGameDirectory();
        if (gd && *gd) {
            AcquireSRWLockShared(&g_ctx.captions.lock);
            bool changed = subs::Config::Lower(gd) != subs::Config::Lower(g_ctx.captions.activeGameDir);
            ReleaseSRWLockShared(&g_ctx.captions.lock);
            if (changed) {
                AcquireSRWLockExclusive(&g_ctx.captions.lock);
                g_ctx.captions.activeGameDir = gd;
                ReleaseSRWLockExclusive(&g_ctx.captions.lock);
                g_ctx.captions.ReloadAllFromDisk(true);
            }
        }
    }
    HookClientEngfuncs(pEnginefuncs);
    int r = orig ? orig(pEnginefuncs, iVersion) : 0;
    g_ctx.engfuncs.store(pEnginefuncs, std::memory_order_release);
    if (pEnginefuncs) {
        if (pEnginefuncs->pfnTextMessageGet &&
            !g_ctx.origTextMsgGet.load(std::memory_order_acquire) &&
            pEnginefuncs->pfnTextMessageGet != Hook_TextMessageGet) {
            void* pTm = reinterpret_cast<void*>(pEnginefuncs->pfnTextMessageGet);
            void* origTm = hook::InstallInlineHook(pTm, reinterpret_cast<void*>(Hook_TextMessageGet),
                                                   &g_ctx.origTextMsgGet);
            core::LogMsg("[client] Hooked pfnTextMessageGet at %p -> %p", pTm, origTm);
        }
        cl_enginefunc_t* cachedClientEng = nullptr;
        {
            HookGuard guard;
            cachedClientEng = g_ctx.clientEngfuncs;
        }
        if (cachedClientEng && cachedClientEng != pEnginefuncs) {
            HookClientEngfuncs(cachedClientEng);
        }
        if (pEnginefuncs->pfnAddCommand) {
            pEnginefuncs->pfnAddCommand("subtitles_reload", Cmd_SubtitlesReload);
            pEnginefuncs->pfnAddCommand("subtitles_clear", Cmd_SubtitlesClear);
            pEnginefuncs->pfnAddCommand("subtitles_style", Cmd_SubtitlesStyle);
            pEnginefuncs->pfnAddCommand("subtitles_mode", Cmd_SubtitlesMode);
            pEnginefuncs->pfnAddCommand("subtitles_debug", Cmd_SubtitlesDebug);
            pEnginefuncs->pfnAddCommand("hev_voice", Cmd_HevVoice);
        }
    }
    return r;
}

void __cdecl Hook_Host_Loadgame_f() {
    auto orig = LoadFn<FnLoadgame>(g_ctx.origLoadgame);
    if (!IsShuttingDown()) {
        auto& st = g_ctx.captions;
        AcquireSRWLockExclusive(&st.lock);
        g_ctx.ClearAllBuffersLocked();
        g_ctx.hev.ResetLocked();
        st.clockPrevTime = -1.0f;
        st.clockFracMs = 0.0f;
        st.lastClientTime = 0.0f;
        g_ctx.resetRequested = false;
        ReleaseSRWLockExclusive(&st.lock);
        g_ctx.hasViewOrg.store(false, std::memory_order_release);
        core::LogMsg("[load] Host_Loadgame_f cleared caption buffers");
    }
    if (orig) orig();
}

void TryHookHw(HMODULE hw, bool inDllMain = false) {
    if (!inDllMain) EnsureModDataLoaded();
    HookGuard guard;
    if (g_ctx.hwHooked.load(std::memory_order_acquire) || !hw) return;
    void* dyn  = hook::FindFunctionByStringXref(hw, "S_StartDynamicSound: %s volume > 255");
    void* stat = hook::FindFunctionByStringXref(hw, "S_StartStaticSound: %s volume > 255");
    void* load = hook::FindFunctionByStringXref(hw, "Loading game from");
    if (dyn)  hook::InstallInlineHook(dyn, reinterpret_cast<void*>(Hook_S_StartDynamicSound), &g_ctx.origDynSound);
    if (stat) hook::InstallInlineHook(stat, reinterpret_cast<void*>(Hook_S_StartStaticSound), &g_ctx.origStatSound);
    if (load) hook::InstallInlineHook(load, reinterpret_cast<void*>(Hook_Host_Loadgame_f), &g_ctx.origLoadgame);
    bool ok = (g_ctx.origDynSound.load(std::memory_order_acquire) != nullptr ||
               g_ctx.origStatSound.load(std::memory_order_acquire) != nullptr);
    g_ctx.hwHooked.store(ok, std::memory_order_release);
    if (!inDllMain) {
        core::LogMsg("[hw] dyn=%p->%p stat=%p->%p load=%p->%p",
                     dyn, g_ctx.origDynSound.load(std::memory_order_relaxed),
                     stat, g_ctx.origStatSound.load(std::memory_order_relaxed),
                     load, g_ctx.origLoadgame.load(std::memory_order_relaxed));
    }
}

void TryHookOpenGL(HMODULE gl, bool inDllMain = false) {
    HookGuard guard;
    if (g_ctx.glHooked.load(std::memory_order_acquire) || !gl) return;
    void* pSwap = reinterpret_cast<void*>(GetProcAddress(gl, "wglSwapBuffers"));
    if (pSwap) {
        void* orig = hook::InstallInlineHook(pSwap, reinterpret_cast<void*>(Hook_WglSwapBuffers),
                                             &g_ctx.origWglSwapBuffers);
        g_ctx.glHooked.store(orig != nullptr, std::memory_order_release);
    }
    if (!inDllMain) {
        core::LogMsg("[gl] wglSwapBuffers=%p->%p",
                     pSwap, g_ctx.origWglSwapBuffers.load(std::memory_order_relaxed));
    }
}

std::string DllBasenameLowerA(LPCSTR path) {
    if (!path || !*path) return {};
    std::string_view sv(path);
    size_t sl = sv.find_last_of("\\/");
    if (sl != std::string_view::npos) sv.remove_prefix(sl + 1);
    return subs::Config::Lower(sv);
}

std::string DllBasenameLowerW(LPCWSTR path) {
    if (!path || !*path) return {};
    std::wstring_view sv(path);
    size_t sl = sv.find_last_of(L"\\/");
    if (sl != std::wstring_view::npos) sv.remove_prefix(sl + 1);
    std::string out;
    out.reserve(sv.size());
    for (wchar_t wc : sv) {
        if (wc >= L'A' && wc <= L'Z') out.push_back(static_cast<char>(wc - L'A' + 'a'));
        else if (wc < 0x80) out.push_back(static_cast<char>(wc));
        else return {}; // target DLLs are strictly ASCII
    }
    return out;
}

void DispatchLoadedModule(HMODULE m, std::string_view base) {
    if (base == "hw.dll") TryHookHw(m);
    else if (base == "client.dll") TryHookClient(m);
    else if (base == "opengl32.dll") TryHookOpenGL(m);
}

constexpr DWORD kDatafileFlags =
    LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE;

HMODULE WINAPI Hook_LoadLibraryA(LPCSTR lpLibFileName) {
    auto orig = LoadFn<FnLoadLibraryA>(g_ctx.origLoadLibraryA);
    HMODULE m = orig ? orig(lpLibFileName) : nullptr;
    if (!IsShuttingDown() && m && lpLibFileName) {
        DWORD savedErr = GetLastError();
        DispatchLoadedModule(m, DllBasenameLowerA(lpLibFileName));
        SetLastError(savedErr);
    }
    return m;
}

HMODULE WINAPI Hook_LoadLibraryW(LPCWSTR lpLibFileName) {
    auto orig = LoadFn<FnLoadLibraryW>(g_ctx.origLoadLibraryW);
    HMODULE m = orig ? orig(lpLibFileName) : nullptr;
    if (!IsShuttingDown() && m && lpLibFileName) {
        DWORD savedErr = GetLastError();
        DispatchLoadedModule(m, DllBasenameLowerW(lpLibFileName));
        SetLastError(savedErr);
    }
    return m;
}

HMODULE WINAPI Hook_LoadLibraryExA(LPCSTR lpLibFileName, HANDLE hFile, DWORD dwFlags) {
    auto orig = LoadFn<FnLoadLibraryExA>(g_ctx.origLoadLibraryExA);
    HMODULE m = orig ? orig(lpLibFileName, hFile, dwFlags) : nullptr;
    if (!IsShuttingDown() && m && lpLibFileName && (dwFlags & kDatafileFlags) == 0) {
        DWORD savedErr = GetLastError();
        DispatchLoadedModule(m, DllBasenameLowerA(lpLibFileName));
        SetLastError(savedErr);
    }
    return m;
}

HMODULE WINAPI Hook_LoadLibraryExW(LPCWSTR lpLibFileName, HANDLE hFile, DWORD dwFlags) {
    auto orig = LoadFn<FnLoadLibraryExW>(g_ctx.origLoadLibraryExW);
    HMODULE m = orig ? orig(lpLibFileName, hFile, dwFlags) : nullptr;
    if (!IsShuttingDown() && m && lpLibFileName && (dwFlags & kDatafileFlags) == 0) {
        DWORD savedErr = GetLastError();
        DispatchLoadedModule(m, DllBasenameLowerW(lpLibFileName));
        SetLastError(savedErr);
    }
    return m;
}

std::string ResolveExeDirUtf8() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return ".";
        if (n < buf.size() - 1) {
            buf.resize(n);
            break;
        }
        if (buf.size() >= 32768) {
            buf.resize(n);
            break;
        }
        buf.resize(buf.size() * 2);
    }
    size_t sl = buf.find_last_of(L"\\/");
    if (sl == std::wstring::npos) return ".";
    return core::WideToUtf8(std::wstring_view(buf.data(), sl));
}

} // namespace

bool IsShuttingDown() noexcept {
    return g_shuttingDown.load(std::memory_order_acquire);
}

void ShutdownMod(bool /*processTerminating*/) {
    g_shuttingDown.store(true, std::memory_order_release);
}

void TryHookClient(HMODULE cl, bool inDllMain) {
    if (!cl) return;
    void* pInit   = reinterpret_cast<void*>(GetProcAddress(cl, "Initialize"));
    void* pRedraw = reinterpret_cast<void*>(GetProcAddress(cl, "HUD_Redraw"));
    // Validate exports before mutating any state (guards against non-GoldSrc DLLs).
    if (!pInit || !pRedraw) return;

    HookGuard guard;
    if (g_ctx.clientHooked.load(std::memory_order_acquire) &&
        cl == g_ctx.hookedClientMod &&
        *static_cast<const uint8_t*>(pRedraw) == 0xE9) {
        return;
    }

    // Reset ONLY client.dll-owned callbacks; hw.dll-owned hooks (CL_AllocDlight,
    // pfnTextMessageGet, pfnHookUserMsg, SPR/FillRGBA/TriAPI, engfuncs) stay intact.
    g_ctx.origInitialize.store(nullptr, std::memory_order_release);
    g_ctx.origHudRedraw.store(nullptr, std::memory_order_release);
    g_ctx.origHudVidInit.store(nullptr, std::memory_order_release);
    g_ctx.origCalcRefdef.store(nullptr, std::memory_order_release);
    g_ctx.origHudReset.store(nullptr, std::memory_order_release);
    g_ctx.origMsgBattery.store(nullptr, std::memory_order_release);
    g_ctx.origMsgHealth.store(nullptr, std::memory_order_release);
    g_ctx.origMsgDamage.store(nullptr, std::memory_order_release);
    g_ctx.origMsgWeapPickup.store(nullptr, std::memory_order_release);
    g_ctx.origMsgFlashlight.store(nullptr, std::memory_order_release);
    g_ctx.clientEngfuncs = nullptr;
    g_ctx.curSprIsHud.store(false, std::memory_order_relaxed);
    {
        AcquireSRWLockExclusive(&g_ctx.sprLock);
        g_ctx.hudSprHandles.clear();
        ReleaseSRWLockExclusive(&g_ctx.sprLock);
    }

    void* pCalc  = reinterpret_cast<void*>(GetProcAddress(cl, "V_CalcRefdef"));
    void* pReset = reinterpret_cast<void*>(GetProcAddress(cl, "HUD_Reset"));

    // Scan Initialize BEFORE installing the inline jump so our own 0xE9 patch is never scanned.
    cl_enginefunc_t* clientEng = FindClientEngfuncs(cl, pInit);
    g_ctx.clientEngfuncs = clientEng;
    if (clientEng && clientEng->pfnGetScreenInfo) {
        HookClientEngfuncs(clientEng, inDllMain);
    }

    hook::InstallInlineHook(pInit,   reinterpret_cast<void*>(Hook_Initialize),   &g_ctx.origInitialize);
    hook::InstallInlineHook(pRedraw, reinterpret_cast<void*>(Hook_HUD_Redraw),   &g_ctx.origHudRedraw);
    if (pCalc)  hook::InstallInlineHook(pCalc,  reinterpret_cast<void*>(Hook_V_CalcRefdef), &g_ctx.origCalcRefdef);
    if (pReset) hook::InstallInlineHook(pReset, reinterpret_cast<void*>(Hook_HUD_Reset),    &g_ctx.origHudReset);

    bool ok = (g_ctx.origInitialize.load(std::memory_order_acquire) != nullptr &&
               g_ctx.origHudRedraw.load(std::memory_order_acquire) != nullptr);
    g_ctx.hookedClientMod = ok ? cl : nullptr;
    g_ctx.clientHooked.store(ok, std::memory_order_release);

    if (!inDllMain) {
        core::LogMsg("[client] mod=%p init=%p->%p redraw=%p->%p calc=%p->%p reset=%p->%p clientEng=%p",
                     reinterpret_cast<void*>(cl),
                     pInit,   g_ctx.origInitialize.load(std::memory_order_relaxed),
                     pRedraw, g_ctx.origHudRedraw.load(std::memory_order_relaxed),
                     pCalc,   g_ctx.origCalcRefdef.load(std::memory_order_relaxed),
                     pReset,  g_ctx.origHudReset.load(std::memory_order_relaxed),
                     reinterpret_cast<void*>(clientEng));
    }
}

void InitMod() {
    auto& st = g_ctx.captions;
    st.exeDir = ResolveExeDirUtf8();
    std::string hlccIni = st.exeDir + "\\hlcc\\subtitles.ini";
    DWORD iniAttr = GetFileAttributesW(core::PathFromUtf8(hlccIni).c_str());
    st.iniPath = (iniAttr != INVALID_FILE_ATTRIBUTES && !(iniAttr & FILE_ATTRIBUTE_DIRECTORY))
        ? hlccIni
        : (st.exeDir + "\\subtitles.ini");
    st.activeGameDir = core::ParseCmdlineGameDir();

    // Never invoke disk I/O or LogMsg from DllMain (OS Loader Lock): pass inDllMain = true.
    if (HMODULE hw = GetModuleHandleW(L"hw.dll")) TryHookHw(hw, true);
    if (HMODULE cl = GetModuleHandleW(L"client.dll")) TryHookClient(cl, true);
    if (HMODULE gl = GetModuleHandleW(L"opengl32.dll")) TryHookOpenGL(gl, true);
    if (HMODULE k32 = GetModuleHandleW(L"kernel32.dll")) {
        if (void* p = reinterpret_cast<void*>(GetProcAddress(k32, "LoadLibraryA"))) {
            hook::InstallInlineHook(p, reinterpret_cast<void*>(Hook_LoadLibraryA), &g_ctx.origLoadLibraryA);
        }
        if (void* p = reinterpret_cast<void*>(GetProcAddress(k32, "LoadLibraryW"))) {
            hook::InstallInlineHook(p, reinterpret_cast<void*>(Hook_LoadLibraryW), &g_ctx.origLoadLibraryW);
        }
        if (void* p = reinterpret_cast<void*>(GetProcAddress(k32, "LoadLibraryExA"))) {
            hook::InstallInlineHook(p, reinterpret_cast<void*>(Hook_LoadLibraryExA), &g_ctx.origLoadLibraryExA);
        }
        if (void* p = reinterpret_cast<void*>(GetProcAddress(k32, "LoadLibraryExW"))) {
            hook::InstallInlineHook(p, reinterpret_cast<void*>(Hook_LoadLibraryExW), &g_ctx.origLoadLibraryExW);
        }
    }
}

} // namespace goldsrc
