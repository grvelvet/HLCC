#include "goldsrc/input_capture.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

#include "core/input_capture_logic.hpp"
#include "core/log.hpp"
#include "goldsrc/hook_x86.hpp"

namespace goldsrc::input_capture {

namespace {

using FnSetCursorPos     = BOOL(WINAPI*)(int, int);
using FnClipCursor       = BOOL(WINAPI*)(const RECT*);
using FnGetCursorPos     = BOOL(WINAPI*)(LPPOINT);
using FnSetCursor        = HCURSOR(WINAPI*)(HCURSOR);
using FnShowCursor       = int(WINAPI*)(BOOL);
using FnGetAsyncKeyState = SHORT(WINAPI*)(int);
using FnGetKeyState      = SHORT(WINAPI*)(int);
using FnGetRawInputData  = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);

template <typename Fn>
inline Fn LoadTrampoline(const std::atomic<void*>& slot) noexcept {
    return reinterpret_cast<Fn>(slot.load(std::memory_order_acquire));
}

struct HookSlots {
    std::atomic<void*> setCursorPos{nullptr};
    std::atomic<void*> clipCursor{nullptr};
    std::atomic<void*> getCursorPos{nullptr};
    std::atomic<void*> setCursor{nullptr};
    std::atomic<void*> showCursor{nullptr};
    std::atomic<void*> getAsyncKeyState{nullptr};
    std::atomic<void*> getKeyState{nullptr};
    std::atomic<void*> getRawInputData{nullptr};
};

// Intentionally immortal so static destructors never race with live OS hooks on exit.
HookSlots& Hk() {
    static HookSlots& s = *new HookSlots();
    return s;
}

thread_local bool t_inOverlay = false;

struct OverlayScope {
    bool prev;
    OverlayScope() noexcept : prev(t_inOverlay) { t_inOverlay = true; }
    ~OverlayScope() noexcept { t_inOverlay = prev; }
};

std::atomic<bool> g_shuttingDown{false};
std::atomic<bool> g_captured{false};
std::atomic<bool> g_suppressButtonsUntilUp{false};
std::atomic<bool> g_hooksAttempted{false};
std::atomic<bool> g_wndWheelSeen{false};
std::atomic<int>  g_owner{static_cast<int>(core::input_capture::CursorOwner::System)};

SRWLOCK g_showLock = SRWLOCK_INIT;
int g_forcedShows = 0;
int g_gameShowCount = 0;
int g_pendingShowDelta = 0;

SRWLOCK g_inputLock = SRWLOCK_INIT;
core::input_capture::VirtualMouse g_vmouse;
bool g_rawLButton = false;
bool g_wndLButton = false;
bool g_wndLPressed = false;
float g_wndWheel = 0.0f;
bool g_escPressed = false;
bool g_backspacePressed = false;
std::wstring g_typedChars;

struct LastRawPacket {
    HRAWINPUT handle = nullptr;
    LONG dx = 0;
    LONG dy = 0;
    USHORT flags = 0;
    USHORT data = 0;
    ULONGLONG atMs = 0;
};
LastRawPacket g_lastRaw{};

// Render-thread only state.
POINT g_frozenPos{};
RECT g_savedClip{};
bool g_hasSavedClip = false;
POINT g_lastScreenPos{};
bool g_hasLastScreenPos = false;
bool g_prevMouseDown = false;
core::input_capture::CursorModeResolver g_resolver;

std::atomic<WNDPROC> g_origWndProc{nullptr};
HWND g_hookedHwnd = nullptr;

bool GameBlocked() noexcept {
    return !g_shuttingDown.load(std::memory_order_acquire) &&
           !t_inOverlay &&
           g_captured.load(std::memory_order_acquire);
}

BOOL RealGetCursorPos(LPPOINT pt) noexcept {
    auto fn = LoadTrampoline<FnGetCursorPos>(Hk().getCursorPos);
    return fn ? fn(pt) : GetCursorPos(pt);
}

BOOL RealSetCursorPos(int x, int y) noexcept {
    auto fn = LoadTrampoline<FnSetCursorPos>(Hk().setCursorPos);
    return fn ? fn(x, y) : SetCursorPos(x, y);
}

BOOL RealClipCursor(const RECT* rc) noexcept {
    auto fn = LoadTrampoline<FnClipCursor>(Hk().clipCursor);
    return fn ? fn(rc) : ClipCursor(rc);
}

HCURSOR RealSetCursor(HCURSOR c) noexcept {
    auto fn = LoadTrampoline<FnSetCursor>(Hk().setCursor);
    return fn ? fn(c) : SetCursor(c);
}

int RealShowCursor(BOOL show) noexcept {
    auto fn = LoadTrampoline<FnShowCursor>(Hk().showCursor);
    return fn ? fn(show) : ShowCursor(show);
}

SHORT RealAsyncKeyState(int vk) noexcept {
    auto fn = LoadTrampoline<FnGetAsyncKeyState>(Hk().getAsyncKeyState);
    return fn ? fn(vk) : GetAsyncKeyState(vk);
}

HCURSOR ArrowCursor() noexcept {
    static const HCURSOR kArrow = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    return kArrow;
}

bool IsMouseVk(int vk) noexcept {
    return vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON ||
           vk == VK_XBUTTON1 || vk == VK_XBUTTON2;
}

bool AnyRealMouseButtonDown() noexcept {
    return (RealAsyncKeyState(VK_LBUTTON) & 0x8000) != 0 ||
           (RealAsyncKeyState(VK_RBUTTON) & 0x8000) != 0 ||
           (RealAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
}

bool ShouldHideMouseButtonFromGame() noexcept {
    if (g_shuttingDown.load(std::memory_order_acquire) || t_inOverlay) return false;
    if (g_captured.load(std::memory_order_acquire)) return true;
    if (g_suppressButtonsUntilUp.load(std::memory_order_acquire)) {
        if (AnyRealMouseButtonDown()) return true;
        g_suppressButtonsUntilUp.store(false, std::memory_order_release);
    }
    return false;
}

bool CursorAtScreenEdge(const POINT& pt) noexcept {
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    return pt.x <= vx || pt.y <= vy || pt.x >= vx + vw - 1 || pt.y >= vy + vh - 1;
}

// -----------------------------------------------------------------------------
// user32.dll detours
// -----------------------------------------------------------------------------

BOOL WINAPI Hook_SetCursorPos(int x, int y) {
    auto orig = LoadTrampoline<FnSetCursorPos>(Hk().setCursorPos);
    if (GameBlocked()) return TRUE;
    return orig ? orig(x, y) : FALSE;
}

BOOL WINAPI Hook_ClipCursor(const RECT* rect) {
    auto orig = LoadTrampoline<FnClipCursor>(Hk().clipCursor);
    if (GameBlocked()) return TRUE;
    return orig ? orig(rect) : FALSE;
}

BOOL WINAPI Hook_GetCursorPos(LPPOINT pt) {
    auto orig = LoadTrampoline<FnGetCursorPos>(Hk().getCursorPos);
    const BOOL ok = orig ? orig(pt) : FALSE;
    if (ok && pt && GameBlocked()) {
        *pt = g_frozenPos;
    }
    return ok;
}

HCURSOR WINAPI Hook_SetCursor(HCURSOR cursor) {
    auto orig = LoadTrampoline<FnSetCursor>(Hk().setCursor);
    if (GameBlocked()) return nullptr;
    return orig ? orig(cursor) : nullptr;
}

int WINAPI Hook_ShowCursor(BOOL show) {
    auto orig = LoadTrampoline<FnShowCursor>(Hk().showCursor);
    if (GameBlocked()) {
        AcquireSRWLockExclusive(&g_showLock);
        const int step = show ? 1 : -1;
        g_gameShowCount += step;
        g_pendingShowDelta += step;
        const int ret = g_gameShowCount;
        ReleaseSRWLockExclusive(&g_showLock);
        return ret;
    }
    return orig ? orig(show) : 0;
}

SHORT WINAPI Hook_GetAsyncKeyState(int vk) {
    auto orig = LoadTrampoline<FnGetAsyncKeyState>(Hk().getAsyncKeyState);
    if (IsMouseVk(vk) && ShouldHideMouseButtonFromGame()) return 0;
    return orig ? orig(vk) : 0;
}

SHORT WINAPI Hook_GetKeyState(int vk) {
    auto orig = LoadTrampoline<FnGetKeyState>(Hk().getKeyState);
    if (IsMouseVk(vk) && ShouldHideMouseButtonFromGame()) return 0;
    return orig ? orig(vk) : 0;
}

UINT WINAPI Hook_GetRawInputData(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData,
                                 PUINT pcbSize, UINT cbSizeHeader) {
    auto orig = LoadTrampoline<FnGetRawInputData>(Hk().getRawInputData);
    const UINT res = orig ? orig(hRawInput, uiCommand, pData, pcbSize, cbSizeHeader) : static_cast<UINT>(-1);
    if (res == static_cast<UINT>(-1) || pData == nullptr || uiCommand != RID_INPUT || !GameBlocked()) {
        return res;
    }
    if (res < offsetof(RAWINPUT, data.mouse) + sizeof(RAWMOUSE)) return res;
    auto* raw = static_cast<RAWINPUT*>(pData);
    if (raw->header.dwType != RIM_TYPEMOUSE) return res;

    RAWMOUSE& m = raw->data.mouse;
    {
        AcquireSRWLockExclusive(&g_inputLock);
        const ULONGLONG now = GetTickCount64();
        const bool samePacket = (g_lastRaw.handle == hRawInput &&
                                 g_lastRaw.dx == m.lLastX &&
                                 g_lastRaw.dy == m.lLastY &&
                                 g_lastRaw.flags == m.usButtonFlags &&
                                 g_lastRaw.data == m.usButtonData &&
                                 now >= g_lastRaw.atMs && (now - g_lastRaw.atMs) < 3);
        if (!samePacket) {
            g_lastRaw = {hRawInput, m.lLastX, m.lLastY, m.usButtonFlags, m.usButtonData, now};
            if ((m.usFlags & MOUSE_MOVE_ABSOLUTE) == 0) {
                g_vmouse.AddDelta(static_cast<float>(m.lLastX), static_cast<float>(m.lLastY));
            }
            const USHORT f = m.usButtonFlags;
            if (f & RI_MOUSE_LEFT_BUTTON_DOWN) g_rawLButton = true;
            if (f & RI_MOUSE_LEFT_BUTTON_UP) g_rawLButton = false;
            if (f & RI_MOUSE_WHEEL) {
                g_vmouse.AddWheel(static_cast<float>(static_cast<SHORT>(m.usButtonData)) /
                                  static_cast<float>(WHEEL_DELTA));
            }
        }
        ReleaseSRWLockExclusive(&g_inputLock);
    }
    m.lLastX = 0;
    m.lLastY = 0;
    m.usButtonFlags = 0;
    m.usButtonData = 0;
    return res;
}

// -----------------------------------------------------------------------------
// Window subclassing
// -----------------------------------------------------------------------------

LRESULT CALLBACK Hook_WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!g_shuttingDown.load(std::memory_order_acquire) &&
        g_captured.load(std::memory_order_acquire)) {
        OverlayScope scope;
        if (msg == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT) {
            const bool isSys = (g_owner.load(std::memory_order_relaxed) ==
                                static_cast<int>(core::input_capture::CursorOwner::System));
            RealSetCursor(isSys ? ArrowCursor() : nullptr);
            return TRUE;
        }
        if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
            AcquireSRWLockExclusive(&g_inputLock);
            g_wndLButton = true;
            g_wndLPressed = true;
            ReleaseSRWLockExclusive(&g_inputLock);
            return 0;
        }
        if (msg == WM_LBUTTONUP) {
            AcquireSRWLockExclusive(&g_inputLock);
            g_wndLButton = false;
            ReleaseSRWLockExclusive(&g_inputLock);
            return 0;
        }
        if (msg == WM_MOUSEWHEEL) {
            g_wndWheelSeen.store(true, std::memory_order_relaxed);
            const float notches = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) /
                                  static_cast<float>(WHEEL_DELTA);
            AcquireSRWLockExclusive(&g_inputLock);
            g_wndWheel += notches;
            ReleaseSRWLockExclusive(&g_inputLock);
            return 0;
        }
        if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) {
            return 0;
        }
        if (msg == WM_INPUT) {
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
        if (msg == WM_KEYDOWN) {
            if (wParam == VK_ESCAPE) {
                AcquireSRWLockExclusive(&g_inputLock);
                g_escPressed = true;
                ReleaseSRWLockExclusive(&g_inputLock);
            } else if (wParam == VK_BACK) {
                AcquireSRWLockExclusive(&g_inputLock);
                g_backspacePressed = true;
                ReleaseSRWLockExclusive(&g_inputLock);
            }
            return 0;
        }
        if (msg == WM_CHAR) {
            wchar_t ch = static_cast<wchar_t>(wParam);
            if (ch >= 0x20 && ch != 0x7F) {
                AcquireSRWLockExclusive(&g_inputLock);
                if (g_typedChars.size() < 64) g_typedChars.push_back(ch);
                ReleaseSRWLockExclusive(&g_inputLock);
            }
            return 0;
        }
        const bool isSysKey = (msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP ||
                               msg == WM_SYSCHAR || msg == WM_SYSDEADCHAR);
        if (msg >= WM_KEYFIRST && msg <= WM_KEYLAST && !isSysKey) {
            return 0;
        }
    }
    WNDPROC orig = g_origWndProc.load(std::memory_order_acquire);
    return orig ? CallWindowProcW(orig, hwnd, msg, wParam, lParam)
                : DefWindowProcW(hwnd, msg, wParam, lParam);
}

void AttachWindow(HWND hwnd) {
    if (!hwnd || hwnd == g_hookedHwnd) return;
    WNDPROC prevOrig = g_origWndProc.load(std::memory_order_acquire);
    if (g_hookedHwnd && prevOrig && IsWindow(g_hookedHwnd)) {
        SetWindowLongPtrW(g_hookedHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(prevOrig));
    }
    auto curProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(hwnd, GWLP_WNDPROC));
    if (curProc && curProc != &Hook_WndProc) {
        g_origWndProc.store(curProc, std::memory_order_release);
    }
    auto installedPrev = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Hook_WndProc)));
    if (installedPrev && installedPrev != &Hook_WndProc) {
        g_origWndProc.store(installedPrev, std::memory_order_release);
    }
    g_hookedHwnd = installedPrev ? hwnd : nullptr;
}

void BeginCapture(HWND hwnd) {
    OverlayScope scope;
    g_suppressButtonsUntilUp.store(false, std::memory_order_relaxed);
    g_wndWheelSeen.store(false, std::memory_order_relaxed);

    RealGetCursorPos(&g_frozenPos);
    g_hasSavedClip = (GetClipCursor(&g_savedClip) != FALSE);
    RealClipCursor(nullptr);

    {
        AcquireSRWLockExclusive(&g_showLock);
        int count = RealShowCursor(TRUE);
        g_forcedShows = 1;
        while (count < 0 && g_forcedShows < 64) {
            count = RealShowCursor(TRUE);
            ++g_forcedShows;
        }
        g_gameShowCount = count - g_forcedShows;
        g_pendingShowDelta = 0;
        ReleaseSRWLockExclusive(&g_showLock);
    }

    POINT client = g_frozenPos;
    const bool hasClient = hwnd && ScreenToClient(hwnd, &client);
    {
        AcquireSRWLockExclusive(&g_inputLock);
        g_lastRaw = {};
        if (hasClient) g_vmouse.Reset(static_cast<float>(client.x), static_cast<float>(client.y));
        else g_vmouse.Reset(g_vmouse.Width() * 0.5f, g_vmouse.Height() * 0.5f);
        g_rawLButton = false;
        g_wndLButton = false;
        g_wndLPressed = false;
        g_wndWheel = 0.0f;
        g_escPressed = false;
        g_backspacePressed = false;
        g_typedChars.clear();
        ReleaseSRWLockExclusive(&g_inputLock);
    }

    g_resolver.Configure(core::input_capture::CursorMode::Auto);
    g_lastScreenPos = g_frozenPos;
    g_hasLastScreenPos = true;
    g_prevMouseDown = (RealAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    g_owner.store(static_cast<int>(g_resolver.Owner()), std::memory_order_relaxed);

    AttachWindow(hwnd);
    RealSetCursor(ArrowCursor());
    g_captured.store(true, std::memory_order_release);
}

void EndCapture() {
    OverlayScope scope;
    g_captured.store(false, std::memory_order_release);
    g_suppressButtonsUntilUp.store(true, std::memory_order_release);

    g_hasLastScreenPos = false;
    g_prevMouseDown = false;
    {
        AcquireSRWLockExclusive(&g_inputLock);
        g_rawLButton = false;
        g_wndLButton = false;
        g_wndLPressed = false;
        g_wndWheel = 0.0f;
        g_escPressed = false;
        g_backspacePressed = false;
        g_typedChars.clear();
        ReleaseSRWLockExclusive(&g_inputLock);
    }
    if (g_hookedHwnd && GetCapture() == g_hookedHwnd) {
        ReleaseCapture();
    }
    if (g_hasSavedClip) RealClipCursor(&g_savedClip);
    RealSetCursorPos(g_frozenPos.x, g_frozenPos.y);

    {
        AcquireSRWLockExclusive(&g_showLock);
        for (int i = 0; i < g_forcedShows; ++i) RealShowCursor(FALSE);
        for (; g_pendingShowDelta > 0; --g_pendingShowDelta) RealShowCursor(TRUE);
        for (; g_pendingShowDelta < 0; ++g_pendingShowDelta) RealShowCursor(FALSE);
        g_forcedShows = 0;
        ReleaseSRWLockExclusive(&g_showLock);
    }
}

} // namespace

void EnsureHooks() {
    if (g_hooksAttempted.exchange(true, std::memory_order_acq_rel)) return;
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (!u32) return;
    auto& h = Hk();
    auto hookFn = [u32](std::atomic<void*>& slot, const char* name, auto detour) {
        if (void* p = reinterpret_cast<void*>(GetProcAddress(u32, name))) {
            hook::InstallInlineHook(p, reinterpret_cast<void*>(detour), &slot);
        }
    };
    hookFn(h.setCursorPos,     "SetCursorPos",     &Hook_SetCursorPos);
    hookFn(h.clipCursor,       "ClipCursor",       &Hook_ClipCursor);
    hookFn(h.getCursorPos,     "GetCursorPos",     &Hook_GetCursorPos);
    hookFn(h.setCursor,        "SetCursor",        &Hook_SetCursor);
    hookFn(h.showCursor,       "ShowCursor",       &Hook_ShowCursor);
    hookFn(h.getAsyncKeyState, "GetAsyncKeyState", &Hook_GetAsyncKeyState);
    hookFn(h.getKeyState,      "GetKeyState",      &Hook_GetKeyState);
    hookFn(h.getRawInputData,  "GetRawInputData",  &Hook_GetRawInputData);
    core::LogMsg("[input] user32 hooks installed: cur=%d show=%d keys=%d raw=%d",
                 h.getCursorPos.load(std::memory_order_relaxed) != nullptr ? 1 : 0,
                 h.showCursor.load(std::memory_order_relaxed) != nullptr ? 1 : 0,
                 h.getAsyncKeyState.load(std::memory_order_relaxed) != nullptr ? 1 : 0,
                 h.getRawInputData.load(std::memory_order_relaxed) != nullptr ? 1 : 0);
}

void SetCaptured(bool captured, HWND hwnd) {
    if (g_shuttingDown.load(std::memory_order_acquire)) return;
    const bool was = g_captured.load(std::memory_order_acquire);
    if (captured && !was) {
        EnsureHooks();
        BeginCapture(hwnd);
    } else if (!captured && was) {
        EndCapture();
    }
    if (captured) {
        OverlayScope scope;
        RealClipCursor(nullptr);
        AttachWindow(hwnd);
    }
}

bool IsCaptured() noexcept {
    return g_captured.load(std::memory_order_acquire);
}

bool IsRealKeyDown(int vk, HWND hwnd) noexcept {
    if (g_shuttingDown.load(std::memory_order_acquire)) return false;
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    if (hwnd && fg != hwnd) {
        DWORD fgPid = 0;
        GetWindowThreadProcessId(fg, &fgPid);
        if (fgPid != GetCurrentProcessId()) return false;
    }
    return (RealAsyncKeyState(vk) & 0x8000) != 0;
}

render::UiInput PollFrameInput(HWND hwnd, int screenW, int screenH) {
    render::UiInput out{};
    if (!g_captured.load(std::memory_order_acquire) || screenW <= 0 || screenH <= 0) {
        return out;
    }

    OverlayScope scope;
    RECT rc{};
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    if (hwnd && GetClientRect(hwnd, &rc)) {
        int cw = rc.right - rc.left;
        int ch = rc.bottom - rc.top;
        if (cw > 0 && ch > 0) {
            scaleX = static_cast<float>(screenW) / static_cast<float>(cw);
            scaleY = static_cast<float>(screenH) / static_cast<float>(ch);
        }
    }

    POINT screen{};
    const bool hasScreen = RealGetCursorPos(&screen) != FALSE;
    const bool sysMoved = hasScreen && g_hasLastScreenPos &&
                          (screen.x != g_lastScreenPos.x || screen.y != g_lastScreenPos.y);
    if (hasScreen) {
        g_lastScreenPos = screen;
        g_hasLastScreenPos = true;
    }

    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    const bool sysVisible = (GetCursorInfo(&ci) != FALSE) && ((ci.flags & CURSOR_SHOWING) != 0);
    const bool atEdge = hasScreen && CursorAtScreenEdge(screen);

    POINT client = screen;
    const bool hasClient = hasScreen && hwnd && ScreenToClient(hwnd, &client);

    float rawWheel = 0.0f;
    float wndWheel = 0.0f;
    bool rawBtn = false;
    bool wndBtn = false;
    bool wndPressed = false;
    core::input_capture::CursorOwner owner{};
    {
        AcquireSRWLockExclusive(&g_inputLock);
        g_vmouse.SetBounds(static_cast<float>(screenW), static_cast<float>(screenH));
        owner = g_resolver.Update(sysMoved, sysVisible, atEdge, g_vmouse.TakeMotion());
        if (g_resolver.SystemTracks() && hasClient) {
            g_vmouse.SyncPosition(static_cast<float>(client.x) * scaleX,
                                  static_cast<float>(client.y) * scaleY);
        }
        out.mouseX = g_vmouse.X();
        out.mouseY = g_vmouse.Y();
        rawWheel = g_vmouse.TakeWheel();
        wndWheel = g_wndWheel;
        g_wndWheel = 0.0f;
        rawBtn = g_rawLButton;
        wndBtn = g_wndLButton;
        wndPressed = g_wndLPressed;
        g_wndLPressed = false;
        out.escPressed = g_escPressed;
        g_escPressed = false;
        out.backspacePressed = g_backspacePressed;
        g_backspacePressed = false;
        out.typedChars.swap(g_typedChars);
        ReleaseSRWLockExclusive(&g_inputLock);
    }

    g_owner.store(static_cast<int>(owner), std::memory_order_relaxed);
    out.drawSoftwareCursor = (owner == core::input_capture::CursorOwner::Software);
    out.wheelDelta = g_wndWheelSeen.load(std::memory_order_relaxed) ? wndWheel : (wndWheel + rawWheel);

    const bool realBtn = (RealAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    const bool down = realBtn || wndBtn || rawBtn;
    out.mouseDown = down;
    out.mousePressed = (down && !g_prevMouseDown) || wndPressed;
    out.mouseReleased = (!down && g_prevMouseDown);
    g_prevMouseDown = down;
    return out;
}

void Shutdown(bool processTerminating) noexcept {
    g_shuttingDown.store(true, std::memory_order_release);
    g_captured.store(false, std::memory_order_release);
    if (!processTerminating && g_hookedHwnd && IsWindow(g_hookedHwnd)) {
        if (WNDPROC orig = g_origWndProc.load(std::memory_order_acquire)) {
            SetWindowLongPtrW(g_hookedHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(orig));
        }
    }
}

} // namespace goldsrc::input_capture
