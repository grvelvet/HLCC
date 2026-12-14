#pragma once

/**
 * @file engine_hooks.hpp
 * @brief Central GoldSrc hook state and engine lifecycle entry points.
 *
 * Owns the single shared EngineContext instance across all translation units
 * (avoiding anonymous-namespace duplication) and bridges hw.dll / client.dll /
 * opengl32.dll callbacks to core/ and render/.
 */

#include <windows.h>

#include <atomic>
#include <unordered_set>

#include "core/caption_state.hpp"
#include "goldsrc/goldsrc.hpp"
#include "goldsrc/hev_restore.hpp"
#include "render/flashlight_gl.hpp"
#include "render/gl_font.hpp"
#include "render/hud_fbo_scaler.hpp"
#include "render/overlay_render.hpp"

namespace goldsrc {

using FnLoadLibraryA   = HMODULE(WINAPI*)(LPCSTR);
using FnLoadLibraryW   = HMODULE(WINAPI*)(LPCWSTR);
using FnLoadLibraryExA = HMODULE(WINAPI*)(LPCSTR, HANDLE, DWORD);
using FnLoadLibraryExW = HMODULE(WINAPI*)(LPCWSTR, HANDLE, DWORD);
using FnStartSound     = void(__cdecl*)(int entnum, int entchannel, sfx_t* sfx, float* origin, float fvol, float attenuation, int flags, int pitch);
using FnInitialize     = int(__cdecl*)(cl_enginefunc_t* pEnginefuncs, int iVersion);
using FnHudRedraw      = int(__cdecl*)(float time, int intermission);
using FnHudVidInit     = int(__cdecl*)(void);
using FnGetScreenInfo  = int(__cdecl*)(SCREENINFO* pscrinfo);
using FnCalcRefdef     = void(__cdecl*)(ref_params_t* pparams);
using FnHudReset       = void(__cdecl*)(void);
using FnTextMsgGet     = client_textmessage_t*(__cdecl*)(const char* pName);
using FnWglSwapBuffers = BOOL(WINAPI*)(HDC);
using FnLoadgame       = void(__cdecl*)(void);
using FnHookUserMsg    = int(__cdecl*)(const char* szMsgName, void* pfn);
using FnUserMsg        = int(__cdecl*)(const char* pszName, int iSize, void* pbuf);
using FnAllocDlight    = dlight_t*(__cdecl*)(int key);
using FnSprLoad        = int(__cdecl*)(const char*);
using FnSprSet         = void(__cdecl*)(int, int, int, int);
using FnSprDraw        = void(__cdecl*)(int, int, int, const void*);
using FnFillRgba       = void(__cdecl*)(int, int, int, int, int, int, int, int);
using FnDrawChar       = int(__cdecl*)(int, int, int, int, int, int);
using FnTriBegin       = void(__cdecl*)(int);
using FnTriEnd         = void(__cdecl*)(void);

template <typename Fn>
inline Fn LoadFn(const std::atomic<void*>& slot) noexcept {
    return reinterpret_cast<Fn>(slot.load(std::memory_order_acquire));
}

struct EngineContext {
    core::CaptionState captions;
    render::OverlayRenderer overlay;
    hud_fbo::HudFboScaler hudFbo;
    gl_flash::GlFlashlight glFlashlight;
    HevRestore hev;
    glfont::GlApi gl;

    std::atomic<cl_enginefunc_t*> engfuncs{nullptr};
    cl_enginefunc_t* clientEngfuncs = nullptr; // protected by g_hookLock
    HMODULE hookedClientMod = nullptr;         // protected by g_hookLock
    std::atomic<int> screenW{0};
    std::atomic<int> screenH{0};

    SRWLOCK viewLock = SRWLOCK_INIT;
    float viewOrg[3] = {0.0f, 0.0f, 0.0f};
    float viewAngles[3] = {0.0f, 0.0f, 0.0f};
    std::atomic<bool> hasViewOrg{false};
    bool resetRequested = false;

    std::atomic<bool> hwHooked{false};
    std::atomic<bool> clientHooked{false};
    std::atomic<bool> glHooked{false};
    std::atomic<bool> hudFboCapturedThisFrame{false};

    int prevHealthMaxX = 0;
    int curHealthMaxX = 0;
    int prevArmorMinX = 100000;
    int curArmorMinX = 100000;

    bool flashlightMsgOn = false;
    ULONGLONG dlightFlashMs = 0;
    int dlightFlashStreak = 0;
    ULONGLONG swayLastRealMs = 0;
    dlight_t dummyFlashDlight{};

    SRWLOCK sprLock = SRWLOCK_INIT;
    std::unordered_set<int> hudSprHandles;
    std::atomic<bool> curSprIsHud{false};

    std::atomic<void*> origLoadLibraryA{nullptr};
    std::atomic<void*> origLoadLibraryW{nullptr};
    std::atomic<void*> origLoadLibraryExA{nullptr};
    std::atomic<void*> origLoadLibraryExW{nullptr};
    std::atomic<void*> origDynSound{nullptr};
    std::atomic<void*> origStatSound{nullptr};
    std::atomic<void*> origInitialize{nullptr};
    std::atomic<void*> origHudRedraw{nullptr};
    std::atomic<void*> origHudVidInit{nullptr};
    std::atomic<void*> origGetScreenInfo{nullptr};
    std::atomic<void*> origCalcRefdef{nullptr};
    std::atomic<void*> origHudReset{nullptr};
    std::atomic<void*> origTextMsgGet{nullptr};
    std::atomic<void*> origWglSwapBuffers{nullptr};
    std::atomic<void*> origLoadgame{nullptr};
    std::atomic<void*> origHookUserMsg{nullptr};
    std::atomic<void*> origMsgBattery{nullptr};
    std::atomic<void*> origMsgHealth{nullptr};
    std::atomic<void*> origMsgDamage{nullptr};
    std::atomic<void*> origMsgWeapPickup{nullptr};
    std::atomic<void*> origMsgFlashlight{nullptr};
    std::atomic<void*> origAllocDlight{nullptr};
    std::atomic<void*> origSprLoad{nullptr};
    std::atomic<void*> origSprSet{nullptr};
    std::atomic<void*> origSprDraw{nullptr};
    std::atomic<void*> origSprDrawHoles{nullptr};
    std::atomic<void*> origSprDrawAdditive{nullptr};
    std::atomic<void*> origFillRgba{nullptr};
    std::atomic<void*> origDrawChar{nullptr};
    std::atomic<void*> origTriBegin{nullptr};
    std::atomic<void*> origTriEnd{nullptr};

    bool IsFlashlightActiveLocked() const noexcept {
        if (origMsgFlashlight.load(std::memory_order_acquire) != nullptr) {
            return flashlightMsgOn;
        }
        ULONGLONG now = GetTickCount64();
        return (dlightFlashStreak >= 6 && dlightFlashMs != 0 &&
                now >= dlightFlashMs && (now - dlightFlashMs) < 160);
    }

    void ClearAllBuffersLocked() {
        captions.ClearBuffersLocked();
        flashlightMsgOn = false;
        dlightFlashMs = 0;
        dlightFlashStreak = 0;
    }
};

extern EngineContext& g_ctx;

void TryHookClient(HMODULE cl, bool inDllMain = false);
void InitMod();
void ShutdownMod(bool processTerminating);
bool IsShuttingDown() noexcept;

} // namespace goldsrc
