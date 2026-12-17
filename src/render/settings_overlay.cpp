#include "render/settings_overlay.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "core/log.hpp"

namespace render {

namespace {

constexpr const char* kEngineVersion = "1.3.0";

struct Color4 {
    uint8_t r, g, b, a;
};

// Exact Half-Life valve/resource/TrackerScheme.res VGUI2 palette
constexpr Color4 kControlBg       { 76,  88,  68, 255}; // #4C5844
constexpr Color4 kControlHover    { 85,  99,  76, 255}; // #55634C
constexpr Color4 kTabInactive     { 66,  77,  59, 255}; // #424D3B
constexpr Color4 kControlDarkBg   { 90, 106,  80, 255}; // #5A6A50 (scrollbar track)
constexpr Color4 kWindowBg        { 62,  70,  55, 255}; // #3E4637 (sunken fields/lists)
constexpr Color4 kRowAlt          { 54,  61,  48, 255};
constexpr Color4 kBorderBright    {136, 145, 128, 255}; // #889180
constexpr Color4 kBorderDark      { 40,  46,  34, 255}; // #282E22
constexpr Color4 kBorderSel       { 24,  28,  20, 255}; // default button outer frame
constexpr Color4 kSliderTrack     { 31,  31,  31, 255}; // #1F1F1F
constexpr Color4 kSliderTick      {127, 140, 127, 255}; // #7F8C7F
constexpr Color4 kSelectionBg     {149, 136,  49, 255}; // #958831
constexpr Color4 kTextBase        {216, 222, 211, 255}; // #D8DED3
constexpr Color4 kTextBright      {255, 255, 255, 255}; // #FFFFFF
constexpr Color4 kTextGold        {196, 181,  80, 255}; // #C4B550
constexpr Color4 kTextDim         {160, 170, 149, 255}; // #A0AA95
constexpr Color4 kStatusOk        {158, 224, 158, 255};
constexpr Color4 kStatusSkip      {230, 207, 110, 255};
constexpr Color4 kStatusMiss      {224, 138, 128, 255};

constexpr std::array<const char*, 7> kFontChoices = {
    "Tahoma", "Segoe UI", "Trebuchet MS", "Verdana", "Arial", "Consolas", "Georgia"
};

bool Hit(float mx, float my, int x, int y, int w, int h) noexcept {
    return mx >= static_cast<float>(x) && mx < static_cast<float>(x + w) &&
           my >= static_cast<float>(y) && my < static_cast<float>(y + h);
}

void DrawRect(glfont::GlApi& gl, int x, int y, int w, int h, Color4 c) {
    if (w <= 0 || h <= 0 || c.a == 0) return;
    gl.glDisable(glfont::GlApi::kTexture2D);
    gl.glColor4ub(c.r, c.g, c.b, c.a);
    gl.glBegin(glfont::GlApi::kQuads);
    gl.glVertex2f(static_cast<float>(x), static_cast<float>(y));
    gl.glVertex2f(static_cast<float>(x + w), static_cast<float>(y));
    gl.glVertex2f(static_cast<float>(x + w), static_cast<float>(y + h));
    gl.glVertex2f(static_cast<float>(x), static_cast<float>(y + h));
    gl.glEnd();
    gl.glEnable(glfont::GlApi::kTexture2D);
}

void DrawRectOutline(glfont::GlApi& gl, int x, int y, int w, int h, Color4 c) {
    if (w <= 1 || h <= 1 || c.a == 0) return;
    DrawRect(gl, x, y, w, 1, c);
    DrawRect(gl, x, y + h - 1, w, 1, c);
    DrawRect(gl, x, y + 1, 1, h - 2, c);
    DrawRect(gl, x + w - 1, y + 1, 1, h - 2, c);
}

// Classic VGUI2 1px raised 3D bevel: bright top/left, dark bottom/right.
void DrawBevelRaised(glfont::GlApi& gl, int x, int y, int w, int h, Color4 fill) {
    if (w <= 0 || h <= 0) return;
    DrawRect(gl, x, y, w, h, fill);
    if (w > 1 && h > 1) {
        DrawRect(gl, x, y, w, 1, kBorderBright);
        DrawRect(gl, x, y, 1, h, kBorderBright);
        DrawRect(gl, x, y + h - 1, w, 1, kBorderDark);
        DrawRect(gl, x + w - 1, y + 1, 1, h - 1, kBorderDark);
    }
}

// Classic VGUI2 1px sunken 3D bevel: dark top/left, bright bottom/right.
void DrawBevelSunken(glfont::GlApi& gl, int x, int y, int w, int h, Color4 fill) {
    if (w <= 0 || h <= 0) return;
    DrawRect(gl, x, y, w, h, fill);
    if (w > 1 && h > 1) {
        DrawRect(gl, x, y, w, 1, kBorderDark);
        DrawRect(gl, x, y, 1, h, kBorderDark);
        DrawRect(gl, x, y + h - 1, w, 1, kBorderBright);
        DrawRect(gl, x + w - 1, y + 1, 1, h - 1, kBorderBright);
    }
}

void DrawEtchedLine(glfont::GlApi& gl, int x, int y, int w) {
    if (w <= 0) return;
    DrawRect(gl, x, y, w, 1, kBorderDark);
    DrawRect(gl, x, y + 1, w, 1, kBorderBright);
}

// Crisp gold checkmark inside a 14x14 sunken VGUI2 checkbox.
void DrawCheckmark(glfont::GlApi& gl, int bx, int by) {
    // Pixel-aligned 2px-thick V-tick
    DrawRect(gl, bx + 3, by + 6, 2, 2, kTextGold);
    DrawRect(gl, bx + 4, by + 7, 2, 2, kTextGold);
    DrawRect(gl, bx + 5, by + 8, 2, 2, kTextGold);
    DrawRect(gl, bx + 6, by + 7, 2, 2, kTextGold);
    DrawRect(gl, bx + 7, by + 6, 2, 2, kTextGold);
    DrawRect(gl, bx + 8, by + 5, 2, 2, kTextGold);
    DrawRect(gl, bx + 9, by + 4, 2, 2, kTextGold);
}

void DrawSmallArrow(glfont::GlApi& gl, int cx, int cy, bool down, Color4 c) {
    if (down) {
        DrawRect(gl, cx - 3, cy - 1, 7, 1, c);
        DrawRect(gl, cx - 2, cy,     5, 1, c);
        DrawRect(gl, cx - 1, cy + 1, 3, 1, c);
        DrawRect(gl, cx,     cy + 2, 1, 1, c);
    } else {
        DrawRect(gl, cx,     cy - 2, 1, 1, c);
        DrawRect(gl, cx - 1, cy - 1, 3, 1, c);
        DrawRect(gl, cx - 2, cy,     5, 1, c);
        DrawRect(gl, cx - 3, cy + 1, 7, 1, c);
    }
}

void DrawResizeGrip(glfont::GlApi& gl, int x1, int y1, bool active) {
    // Classic 3-stripe diagonal VGUI2 resize grip in bottom-right corner
    Color4 hi = active ? kTextGold : kBorderBright;
    Color4 lo = kBorderDark;
    for (int s = 0; s < 3; ++s) {
        int span = 3 + s * 3;
        for (int i = 0; i < span; ++i) {
            int px = x1 - 3 - span + i;
            int py = y1 - 3 - i;
            DrawRect(gl, px, py, 1, 1, hi);
            DrawRect(gl, px + 1, py + 1, 1, 1, lo);
        }
    }
}

void DrawSoftwareCursor(glfont::GlApi& gl, float x, float y) {
    gl.glDisable(glfont::GlApi::kTexture2D);
    const float pts[4][2] = {
        {x,         y},
        {x,         y + 16.0f},
        {x + 4.5f,  y + 12.0f},
        {x + 11.5f, y + 11.5f},
    };
    gl.glColor4ub(250, 250, 250, 255);
    gl.glBegin(glfont::GlApi::kTriangleFan);
    for (const auto& p : pts) gl.glVertex2f(p[0], p[1]);
    gl.glEnd();

    gl.glColor4ub(15, 15, 18, 255);
    gl.glBegin(glfont::GlApi::kLineLoop);
    for (const auto& p : pts) gl.glVertex2f(p[0], p[1]);
    gl.glEnd();
    gl.glEnable(glfont::GlApi::kTexture2D);
}

std::wstring TruncateToWidth(glfont::GlApi& gl, glfont::FontAtlas& font, const std::wstring& s, int maxW) {
    if (maxW <= 12 || s.empty()) return {};
    if (font.MeasureWidth(gl, s) <= maxW) return s;
    const std::wstring ell = L"...";
    const int ellW = font.MeasureWidth(gl, ell);
    if (ellW >= maxW) return ell;
    std::wstring out;
    out.reserve(s.size());
    int curW = 0;
    for (wchar_t ch : s) {
        const glfont::Glyph* g = font.GetGlyph(gl, ch);
        int adv = g ? g->advance : 6;
        if (curW + adv + ellW > maxW) break;
        out.push_back(ch);
        curW += adv;
    }
    out += ell;
    return out;
}

std::wstring ToLowerWide(std::wstring_view sv) {
    std::wstring out(sv);
    if (!out.empty()) {
        CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
    }
    return out;
}

std::wstring FmtFloatW(float v, const wchar_t* fmt) {
    wchar_t buf[32];
    std::swprintf(buf, 32, fmt, static_cast<double>(v));
    return buf;
}

struct DeferredDropdown {
    int id = 0;
    int x = 0, y = 0, w = 0;
    std::vector<std::wstring> labels;
    int selectedIdx = 0;
};

} // namespace

void SettingsOverlay::Render(glfont::GlApi& gl, core::CaptionState& state, int screenW, int screenH,
                             const UiInput& input, const SettingsCallbacks& cb) {
    if (!open_ || screenW <= 0 || screenH <= 0) return;
    if (!gl.Load()) return;
    HGLRC ctx = gl.wglGetCurrentContext();
    if (!ctx) return;
    gl.ResolveExtensions();

    bool actionCancel = false;
    if (input.escPressed) {
        if (openComboId_ != 0) {
            openComboId_ = 0;
        } else if (searchFocused_) {
            searchFocused_ = false;
        } else {
            actionCancel = true;
        }
    }

    const int kTitleH = 28;
    const int kPad = 10;
    const int kTabH = 24;
    const int kFooterH = 38;

    const int minW = std::min(540, std::max(440, screenW - 24));
    const int minH = std::min(360, std::max(300, screenH - 40));
    const int maxW = std::max(minW, screenW - 24);
    const int maxH = std::max(minH, screenH - 36);

    if (!posInitialized_) {
        winW_ = std::clamp(640, minW, maxW);
        winH_ = std::clamp(490, minH, maxH);
        winX_ = (screenW - winW_) / 2;
        winY_ = std::max(18, (screenH - winH_) / 2 - 20);
        posInitialized_ = true;
    }

    if (!input.mouseDown) {
        draggingWin_ = false;
        draggingScroll_ = false;
        resizingMask_ = 0;
        activeSliderId_ = 0;
    }

    // Resize hit-testing: bottom-right grip (14x14) + right edge (6px) + bottom edge (6px)
    const int gripSz = 14;
    const bool overCorner = Hit(input.mouseX, input.mouseY, winX_ + winW_ - gripSz, winY_ + winH_ - gripSz, gripSz, gripSz);
    const bool overRight  = !overCorner && Hit(input.mouseX, input.mouseY, winX_ + winW_ - 6, winY_ + kTitleH, 6, winH_ - kTitleH);
    const bool overBottom = !overCorner && Hit(input.mouseX, input.mouseY, winX_, winY_ + winH_ - 6, winW_, 6);
    const int hoverResizeMask = overCorner ? 3 : (overRight ? 1 : (overBottom ? 2 : 0));

    if (input.mousePressed && hoverResizeMask != 0 && openComboId_ == 0 && !draggingWin_ && !draggingScroll_) {
        resizingMask_ = hoverResizeMask;
        resizeStartMouseX_ = static_cast<int>(input.mouseX);
        resizeStartMouseY_ = static_cast<int>(input.mouseY);
        resizeStartW_ = winW_;
        resizeStartH_ = winH_;
        searchFocused_ = false;
    }
    if (resizingMask_ != 0 && input.mouseDown) {
        if (resizingMask_ & 1) {
            int dx = static_cast<int>(input.mouseX) - resizeStartMouseX_;
            winW_ = std::clamp(resizeStartW_ + dx, minW, std::min(maxW, screenW - winX_ - 8));
        }
        if (resizingMask_ & 2) {
            int dy = static_cast<int>(input.mouseY) - resizeStartMouseY_;
            winH_ = std::clamp(resizeStartH_ + dy, minH, std::min(maxH, screenH - winY_ - 8));
        }
    }

    winW_ = std::clamp(winW_, minW, maxW);
    winH_ = std::clamp(winH_, minH, maxH);
    winX_ = std::clamp(winX_, 8, std::max(8, screenW - winW_ - 8));
    winY_ = std::clamp(winY_, 8, std::max(8, screenH - winH_ - 8));

    gl.glPushAttrib(glfont::GlApi::kAllAttribBits);
    gl.glPushClientAttrib(glfont::GlApi::kClientAllAttribBits);

    if (!uiFont_.EnsureReady(gl, ctx, L"Tahoma", 14, false, false).has_value() ||
        !uiBold_.EnsureReady(gl, ctx, L"Tahoma", 14, false, true).has_value() ||
        !uiSmall_.EnsureReady(gl, ctx, L"Tahoma", 13, false, false).has_value()) {
        gl.glPopClientAttrib();
        gl.glPopAttrib();
        return;
    }

    glfont::GlApi::GLint prevProg = 0;
    if (gl.glGetIntegerv && gl.glUseProgram) {
        gl.glGetIntegerv(glfont::GlApi::kCurrentProgram, &prevProg);
        if (prevProg != 0) gl.glUseProgram(0);
    }
    if (gl.glViewport) gl.glViewport(0, 0, screenW, screenH);
    if (gl.glActiveTextureARB) {
        for (int u = 1; u <= 3; ++u) {
            gl.glActiveTextureARB(glfont::GlApi::kTexture0 + static_cast<unsigned int>(u));
            gl.glDisable(glfont::GlApi::kTexture2D);
        }
        gl.glActiveTextureARB(glfont::GlApi::kTexture0);
    }

    gl.glDisable(glfont::GlApi::kDepthTest);
    gl.glDisable(glfont::GlApi::kCullFace);
    gl.glDisable(glfont::GlApi::kScissorTest);
    gl.glDisable(glfont::GlApi::kAlphaTest);
    gl.glDisable(glfont::GlApi::kLighting);
    gl.glDisable(glfont::GlApi::kFog);
    gl.glDepthMask(0);
    gl.glEnable(glfont::GlApi::kBlend);
    gl.glBlendFunc(glfont::GlApi::kSrcAlpha, glfont::GlApi::kOneMinusSrcAlpha);
    gl.glEnable(glfont::GlApi::kTexture2D);
    gl.glTexEnvi(glfont::GlApi::kTextureEnv, glfont::GlApi::kTextureEnvMode, glfont::GlApi::kModulate);

    gl.glMatrixMode(glfont::GlApi::kProjection);
    gl.glPushMatrix();
    gl.glLoadIdentity();
    gl.glOrtho(0.0, static_cast<double>(screenW), static_cast<double>(screenH), 0.0, -1.0, 1.0);
    gl.glMatrixMode(glfont::GlApi::kModelview);
    gl.glPushMatrix();
    gl.glLoadIdentity();
    gl.glMatrixMode(glfont::GlApi::kTexture);
    gl.glPushMatrix();
    gl.glLoadIdentity();

    // Deferred off-lock actions
    bool actionSave = false;
    bool actionCloseAfterSave = false;
    bool actionReload = false;
    bool actionLangChanged = false;
    bool actionHudHooksNeeded = false;
    bool updateLogCtx = false;
    bool logCtxEnabled = false;
    std::string logCtxExeDir;

    // Title bar buttons: [RU/EN] [X]
    const int closeBtnW = 19;
    const int closeBtnH = 18;
    const int closeBtnX = winX_ + winW_ - closeBtnW - 6;
    const int closeBtnY = winY_ + 5;
    const int langBtnW  = 28;
    const int langBtnH  = 18;
    const int langBtnX  = closeBtnX - langBtnW - 4;
    const int langBtnY  = closeBtnY;

    const bool overClose = Hit(input.mouseX, input.mouseY, closeBtnX, closeBtnY, closeBtnW, closeBtnH);
    const bool overLang  = Hit(input.mouseX, input.mouseY, langBtnX, langBtnY, langBtnW, langBtnH);

    if (input.mousePressed && !overClose && !overLang && openComboId_ == 0 && resizingMask_ == 0 &&
        Hit(input.mouseX, input.mouseY, winX_, winY_, winW_, kTitleH)) {
        draggingWin_ = true;
        dragOffX_ = static_cast<int>(input.mouseX) - winX_;
        dragOffY_ = static_cast<int>(input.mouseY) - winY_;
        searchFocused_ = false;
    }
    if (draggingWin_ && input.mouseDown) {
        winX_ = std::clamp(static_cast<int>(input.mouseX) - dragOffX_, 8, std::max(8, screenW - winW_ - 8));
        winY_ = std::clamp(static_cast<int>(input.mouseY) - dragOffY_, 8, std::max(8, screenH - winH_ - 8));
    }

    AcquireSRWLockExclusive(&state.lock);
    auto& cfg = state.cfg;
    const bool ru = cfg.IsUiRussian();
    auto tr = [ru](const wchar_t* en, const wchar_t* r) -> const wchar_t* { return ru ? r : en; };

    auto drawVguiButton = [&](int x, int y, int w, int h, const wchar_t* lbl,
                              bool isDefault, bool allowClick, glfont::FontAtlas& fnt) -> bool {
        bool hov = allowClick && Hit(input.mouseX, input.mouseY, x, y, w, h);
        bool pressed = hov && input.mouseDown;
        if (isDefault) {
            DrawRectOutline(gl, x - 1, y - 1, w + 2, h + 2, kBorderSel);
        }
        if (pressed) {
            DrawBevelSunken(gl, x, y, w, h, kControlBg);
        } else {
            DrawBevelRaised(gl, x, y, w, h, hov ? kControlHover : kControlBg);
        }
        Color4 tc = pressed ? kTextGold : ((hov || isDefault) ? kTextBright : kTextBase);
        int tw = fnt.MeasureWidth(gl, lbl);
        int off = pressed ? 1 : 0;
        fnt.DrawText(gl, x + (w - tw) / 2 + off, y + (h - fnt.LineHeight()) / 2 + off,
                     lbl, tc.r, tc.g, tc.b, 255, false);
        return hov && input.mousePressed;
    };

    // -------------------------------------------------------------------------
    // Main VGUI2 Window Frame & Title Bar
    // -------------------------------------------------------------------------
    DrawRect(gl, winX_ + 4, winY_ + 4, winW_, winH_, Color4{0, 0, 0, 120});
    DrawBevelRaised(gl, winX_, winY_, winW_, winH_, kControlBg);

    // Lambda icon badge + Title text
    DrawBevelSunken(gl, winX_ + 8, winY_ + 6, 16, 16, kWindowBg);
    int lw = uiBold_.MeasureWidth(gl, L"\u03BB");
    uiBold_.DrawText(gl, winX_ + 8 + (16 - lw) / 2, winY_ + 6 + (16 - uiBold_.LineHeight()) / 2,
                     L"\u03BB", kTextGold.r, kTextGold.g, kTextGold.b, 255, false);

    std::wstring title = L"HLCC v" + core::Utf8ToWide(kEngineVersion) + L" [" +
                         core::Utf8ToWide(state.activeGameDir) + L"] \u2014 " +
                         tr(L"Settings (F8)", L"\u041D\u0430\u0441\u0442\u0440\u043E\u0439\u043A\u0438 (F8)");
    uiBold_.DrawText(gl, winX_ + 30, winY_ + (kTitleH - uiBold_.LineHeight()) / 2,
                     title, kTextBright.r, kTextBright.g, kTextBright.b, 255, false);

    // Compact [RU/EN] and [X] buttons in title bar
    const bool allowChromeClick = !draggingWin_ && !draggingScroll_ && resizingMask_ == 0 &&
                                  activeSliderId_ == 0 && openComboId_ == 0;
    if (drawVguiButton(langBtnX, langBtnY, langBtnW, langBtnH, ru ? L"RU" : L"EN", false, allowChromeClick, uiSmall_)) {
        cfg.ui_lang = ru ? "en" : "ru";
        dirty_ = true;
    }
    if (drawVguiButton(closeBtnX, closeBtnY, closeBtnW, closeBtnH, L"x", false, allowChromeClick, uiBold_)) {
        actionCancel = true;
    }

    // -------------------------------------------------------------------------
    // PropertySheet Tabs + Page Box
    // -------------------------------------------------------------------------
    const int pageX = winX_ + kPad;
    const int tabsY = winY_ + kTitleH + 4;
    const int pageY = tabsY + kTabH;
    const int pageW = winW_ - kPad * 2;
    const int pageH = (winY_ + winH_ - kFooterH) - pageY - 4;

    // Draw page frame first, then tabs on top so active tab merges into page border!
    DrawBevelRaised(gl, pageX, pageY, pageW, pageH, kControlBg);

    const wchar_t* tabLabels[3] = {
        tr(L"Subtitles", L"\u0421\u0443\u0431\u0442\u0438\u0442\u0440\u044B"),
        tr(L"Appearance & HUD", L"\u0412\u043D\u0435\u0448\u043D\u0438\u0439 \u0432\u0438\u0434 \u0438 HUD"),
        tr(L"Audio Log", L"\u0414\u0438\u0430\u0433\u043D\u043E\u0441\u0442\u0438\u043A\u0430 \u0437\u0432\u0443\u043A\u0430"),
    };
    int curTabX = pageX + 2;
    for (int t = 0; t < 3; ++t) {
        int tw = uiFont_.MeasureWidth(gl, tabLabels[t]) + 22;
        bool active = (activeTab_ == t);
        int ty = active ? (tabsY - 1) : (tabsY + 1);
        int th = active ? (kTabH + 2) : (kTabH - 1);
        bool hov = allowChromeClick && Hit(input.mouseX, input.mouseY, curTabX, ty, tw, th);

        DrawRect(gl, curTabX, ty, tw, th, active ? kControlBg : kTabInactive);
        DrawRect(gl, curTabX, ty, tw, 1, kBorderBright);
        DrawRect(gl, curTabX, ty, 1, th, kBorderBright);
        DrawRect(gl, curTabX + tw - 1, ty + 1, 1, th - 1, kBorderDark);
        if (active) {
            // Erase page top border directly under active tab for authentic VGUI2 PropertySheet look
            DrawRect(gl, curTabX + 1, pageY, tw - 2, 2, kControlBg);
        }
        Color4 tc = active ? kTextGold : (hov ? kTextBase : kTextDim);
        uiFont_.DrawText(gl, curTabX + 11, ty + (th - uiFont_.LineHeight()) / 2,
                         tabLabels[t], tc.r, tc.g, tc.b, 255, false);
        if (hov && input.mousePressed && !active) {
            activeTab_ = t;
            activeSliderId_ = 0;
            openComboId_ = 0;
            searchFocused_ = false;
        }
        curTabX += tw + 2;
    }

    // -------------------------------------------------------------------------
    // Content Viewport & Scrollbar Geometry
    // -------------------------------------------------------------------------
    const int sbW = 14;
    const int sbX = pageX + pageW - sbW - 2;
    const int sbY = pageY + 2;
    const int sbH = pageH - 4;

    const int bodyX = pageX + 12;
    const int bodyY = pageY + 8;
    const int bodyW = (sbX - 8) - bodyX;
    const int bodyH = pageH - 16;

    const bool mouseInBody = Hit(input.mouseX, input.mouseY, pageX + 2, pageY + 2, pageW - 4, pageH - 4);
    const bool allowBodyClicks = mouseInBody && !draggingWin_ && !draggingScroll_ &&
                                 resizingMask_ == 0 && openComboId_ == 0;

    auto setScissor = [&](int sx, int sy, int sw, int sh) {
        int glY = screenH - (sy + sh);
        gl.glEnable(glfont::GlApi::kScissorTest);
        gl.glScissor(std::max(0, sx), std::max(0, glY), std::max(0, sw), std::max(0, sh));
    };

    const int labelColW = std::min(195, bodyW * 36 / 100);
    const int ctrlColX = bodyX + labelColW + 8;
    const int ctrlColW = bodyW - labelColW - 10;
    int nextSliderId = 100;

    int curY = bodyY - static_cast<int>(scrollY_[activeTab_]);
    const int contentStartY = curY;

    DeferredDropdown deferredDropdown{};
    bool dropdownTriggerClicked = false;

    auto isRowVisible = [&](int y, int h) -> bool {
        return (y + h >= bodyY) && (y <= bodyY + bodyH);
    };

    auto drawSection = [&](const wchar_t* text) {
        if (curY != contentStartY) curY += 8;
        if (isRowVisible(curY, 20)) {
            uiBold_.DrawText(gl, bodyX, curY + 1, text, kTextGold.r, kTextGold.g, kTextGold.b, 255, false);
            int tw = uiBold_.MeasureWidth(gl, text);
            DrawEtchedLine(gl, bodyX + tw + 8, curY + 8, std::max(0, bodyW - tw - 8));
        }
        curY += 22;
    };

    auto drawCheckboxAt = [&](int x, int y, int w, const wchar_t* label, bool& val) -> bool {
        const int rowH = 22;
        bool hov = allowBodyClicks && activeSliderId_ == 0 && Hit(input.mouseX, input.mouseY, x, y, w, rowH);
        const int box = 14;
        const int by = y + (rowH - box) / 2;
        DrawBevelSunken(gl, x, by, box, box, kWindowBg);
        if (val) DrawCheckmark(gl, x, by);
        Color4 tc = hov ? kTextBright : kTextBase;
        uiFont_.DrawText(gl, x + box + 8, y + (rowH - uiFont_.LineHeight()) / 2,
                         label, tc.r, tc.g, tc.b, 255, false);
        if (hov && input.mousePressed) {
            val = !val;
            dirty_ = true;
            return true;
        }
        return false;
    };

    auto drawCheckbox = [&](const wchar_t* label, bool& val) -> bool {
        const int rowH = 22;
        bool changed = false;
        if (isRowVisible(curY, rowH)) {
            changed = drawCheckboxAt(bodyX, curY, bodyW, label, val);
        }
        curY += rowH + 2;
        return changed;
    };

    auto drawCheckboxPair = [&](const wchar_t* lbl1, bool& v1, const wchar_t* lbl2, bool& v2) -> bool {
        const int rowH = 22;
        bool changed = false;
        if (isRowVisible(curY, rowH)) {
            int halfW = (bodyW - 10) / 2;
            if (drawCheckboxAt(bodyX, curY, halfW, lbl1, v1)) changed = true;
            if (drawCheckboxAt(bodyX + halfW + 10, curY, halfW, lbl2, v2)) changed = true;
        }
        curY += rowH + 2;
        return changed;
    };

    // Classic VGUI2 radio group: fixed labels with 13x13 sunken box + gold square dot
    auto drawRadioRow = [&](const wchar_t* label, const wchar_t* const* opts, int count, int& idx) -> bool {
        const int rowH = 24;
        bool changed = false;
        if (isRowVisible(curY, rowH)) {
            uiFont_.DrawText(gl, bodyX, curY + (rowH - uiFont_.LineHeight()) / 2,
                             label, kTextBase.r, kTextBase.g, kTextBase.b, 255, false);
            int rx = ctrlColX;
            const int box = 13;
            for (int i = 0; i < count; ++i) {
                int tw = uiFont_.MeasureWidth(gl, opts[i]);
                int itemW = box + 6 + tw;
                bool sel = (idx == i);
                bool hov = allowBodyClicks && activeSliderId_ == 0 && Hit(input.mouseX, input.mouseY, rx, curY, itemW + 6, rowH);
                int by = curY + (rowH - box) / 2;
                DrawBevelSunken(gl, rx, by, box, box, kWindowBg);
                if (sel) {
                    DrawRect(gl, rx + 3, by + 3, box - 6, box - 6, kTextGold);
                }
                Color4 tc = sel ? kTextGold : (hov ? kTextBright : kTextBase);
                uiFont_.DrawText(gl, rx + box + 6, curY + (rowH - uiFont_.LineHeight()) / 2,
                                 opts[i], tc.r, tc.g, tc.b, 255, false);
                if (hov && input.mousePressed && !sel) {
                    idx = i;
                    dirty_ = true;
                    changed = true;
                }
                rx += itemW + 16;
            }
        }
        curY += rowH + 3;
        return changed;
    };

    // Classic VGUI2 ComboBox dropdown
    auto drawComboRow = [&](int comboId, const wchar_t* label, const std::vector<std::wstring>& opts, int curIdx) {
        const int rowH = 24;
        if (isRowVisible(curY, rowH)) {
            uiFont_.DrawText(gl, bodyX, curY + (rowH - uiFont_.LineHeight()) / 2,
                             label, kTextBase.r, kTextBase.g, kTextBase.b, 255, false);
            const int cbW = std::min(220, ctrlColW);
            const int cbH = 22;
            const int cbY = curY + 1;
            const int arrowW = 18;
            bool hov = mouseInBody && !draggingWin_ && !draggingScroll_ && activeSliderId_ == 0 &&
                       (openComboId_ == 0 || openComboId_ == comboId) &&
                       Hit(input.mouseX, input.mouseY, ctrlColX, cbY, cbW, cbH);

            DrawBevelSunken(gl, ctrlColX, cbY, cbW, cbH, kWindowBg);
            DrawBevelRaised(gl, ctrlColX + cbW - arrowW - 1, cbY + 1, arrowW, cbH - 2,
                            hov ? kControlHover : kControlBg);
            DrawSmallArrow(gl, ctrlColX + cbW - arrowW / 2 - 1, cbY + cbH / 2, true,
                           hov ? kTextBright : kTextDim);

            if (curIdx >= 0 && curIdx < static_cast<int>(opts.size())) {
                std::wstring shown = TruncateToWidth(gl, uiFont_, opts[curIdx], cbW - arrowW - 12);
                uiFont_.DrawText(gl, ctrlColX + 6, cbY + (cbH - uiFont_.LineHeight()) / 2,
                                 shown, kTextBase.r, kTextBase.g, kTextBase.b, 255, false);
            }

            if (hov && input.mousePressed) {
                openComboId_ = (openComboId_ == comboId) ? 0 : comboId;
                dropdownTriggerClicked = true;
            }

            if (openComboId_ == comboId) {
                deferredDropdown.id = comboId;
                deferredDropdown.x = ctrlColX;
                deferredDropdown.y = cbY + cbH;
                deferredDropdown.w = cbW;
                deferredDropdown.labels = opts;
                deferredDropdown.selectedIdx = curIdx;
            }
        }
        curY += rowH + 3;
    };

    // Classic VGUI2 Slider: dark sunken groove + tick marks + raised thumb + [-][+] + sunken value box
    auto drawSliderInt = [&](const wchar_t* label, int& val, int lo, int hi, int step,
                             const wchar_t* suffix = L"") -> bool {
        const int sid = nextSliderId++;
        const int rowH = 26;
        bool changed = false;
        if (isRowVisible(curY, rowH)) {
            uiFont_.DrawText(gl, bodyX, curY + (rowH - uiFont_.LineHeight()) / 2 - 1,
                             label, kTextBase.r, kTextBase.g, kTextBase.b, 255, false);

            const int stepW = 18;
            const int valW = 54;
            const int trackX = ctrlColX + stepW + 5;
            const int trackW = std::max(70, ctrlColW - stepW * 2 - valW - 16);
            const int trackY = curY + 8;
            const int trackH = 5;

            if (drawVguiButton(ctrlColX, curY + 3, stepW, 18, L"-", false,
                               allowBodyClicks && activeSliderId_ == 0, uiBold_)) {
                int nv = std::clamp(val - step, lo, hi);
                if (nv != val) { val = nv; dirty_ = true; changed = true; }
            }

            bool hovT = allowBodyClicks && Hit(input.mouseX, input.mouseY, trackX - 4, curY + 1, trackW + 8, rowH - 2);
            if (hovT && input.mousePressed) activeSliderId_ = sid;
            if (activeSliderId_ == sid && input.mouseDown) {
                float t = std::clamp((input.mouseX - static_cast<float>(trackX)) / static_cast<float>(trackW), 0.0f, 1.0f);
                int raw = lo + static_cast<int>(std::lround(t * static_cast<float>(hi - lo)));
                if (step > 1) raw = lo + ((raw - lo + step / 2) / step) * step;
                int nv = std::clamp(raw, lo, hi);
                if (nv != val) { val = nv; dirty_ = true; changed = true; }
            }

            // Sunken groove + 7 VGUI2 ticks
            DrawBevelSunken(gl, trackX, trackY, trackW, trackH, kSliderTrack);
            for (int ti = 0; ti < 7; ++ti) {
                int tx = trackX + (trackW - 1) * ti / 6;
                DrawRect(gl, tx, trackY + trackH + 3, 1, 3, kSliderTick);
            }
            float norm = (hi > lo) ? std::clamp(static_cast<float>(val - lo) / static_cast<float>(hi - lo), 0.0f, 1.0f) : 0.0f;
            int thumbX = trackX + static_cast<int>(std::lround(norm * static_cast<float>(trackW))) - 4;
            DrawBevelRaised(gl, thumbX, curY + 3, 9, 15, (activeSliderId_ == sid || hovT) ? kControlHover : kControlBg);

            int plusX = trackX + trackW + 5;
            if (drawVguiButton(plusX, curY + 3, stepW, 18, L"+", false,
                               allowBodyClicks && activeSliderId_ == 0, uiBold_)) {
                int nv = std::clamp(val + step, lo, hi);
                if (nv != val) { val = nv; dirty_ = true; changed = true; }
            }

            int valX = plusX + stepW + 6;
            DrawBevelSunken(gl, valX, curY + 3, valW, 18, kWindowBg);
            std::wstring vtxt = std::to_wstring(val) + suffix;
            int vw = uiSmall_.MeasureWidth(gl, vtxt);
            uiSmall_.DrawText(gl, valX + valW - vw - 5, curY + 3 + (18 - uiSmall_.LineHeight()) / 2,
                              vtxt, kTextBase.r, kTextBase.g, kTextBase.b, 255, false);
        }
        curY += rowH + 2;
        return changed;
    };

    auto drawSliderFloat = [&](const wchar_t* label, float& val, float lo, float hi, float step,
                               const wchar_t* fmt) -> bool {
        const int sid = nextSliderId++;
        const int rowH = 26;
        bool changed = false;
        if (isRowVisible(curY, rowH)) {
            uiFont_.DrawText(gl, bodyX, curY + (rowH - uiFont_.LineHeight()) / 2 - 1,
                             label, kTextBase.r, kTextBase.g, kTextBase.b, 255, false);

            const int stepW = 18;
            const int valW = 54;
            const int trackX = ctrlColX + stepW + 5;
            const int trackW = std::max(70, ctrlColW - stepW * 2 - valW - 16);
            const int trackY = curY + 8;
            const int trackH = 5;

            if (drawVguiButton(ctrlColX, curY + 3, stepW, 18, L"-", false,
                               allowBodyClicks && activeSliderId_ == 0, uiBold_)) {
                float nv = std::clamp(val - step, lo, hi);
                if (std::fabs(nv - val) > 1e-4f) { val = nv; dirty_ = true; changed = true; }
            }

            bool hovT = allowBodyClicks && Hit(input.mouseX, input.mouseY, trackX - 4, curY + 1, trackW + 8, rowH - 2);
            if (hovT && input.mousePressed) activeSliderId_ = sid;
            if (activeSliderId_ == sid && input.mouseDown) {
                float t = std::clamp((input.mouseX - static_cast<float>(trackX)) / static_cast<float>(trackW), 0.0f, 1.0f);
                float raw = lo + t * (hi - lo);
                if (step > 0.0f) raw = lo + std::round((raw - lo) / step) * step;
                float nv = std::clamp(raw, lo, hi);
                if (std::fabs(nv - val) > 1e-4f) { val = nv; dirty_ = true; changed = true; }
            }

            DrawBevelSunken(gl, trackX, trackY, trackW, trackH, kSliderTrack);
            for (int ti = 0; ti < 7; ++ti) {
                int tx = trackX + (trackW - 1) * ti / 6;
                DrawRect(gl, tx, trackY + trackH + 3, 1, 3, kSliderTick);
            }
            float norm = (hi > lo) ? std::clamp((val - lo) / (hi - lo), 0.0f, 1.0f) : 0.0f;
            int thumbX = trackX + static_cast<int>(std::lround(norm * static_cast<float>(trackW))) - 4;
            DrawBevelRaised(gl, thumbX, curY + 3, 9, 15, (activeSliderId_ == sid || hovT) ? kControlHover : kControlBg);

            int plusX = trackX + trackW + 5;
            if (drawVguiButton(plusX, curY + 3, stepW, 18, L"+", false,
                               allowBodyClicks && activeSliderId_ == 0, uiBold_)) {
                float nv = std::clamp(val + step, lo, hi);
                if (std::fabs(nv - val) > 1e-4f) { val = nv; dirty_ = true; changed = true; }
            }

            int valX = plusX + stepW + 6;
            DrawBevelSunken(gl, valX, curY + 3, valW, 18, kWindowBg);
            std::wstring vtxt = FmtFloatW(val, fmt);
            int vw = uiSmall_.MeasureWidth(gl, vtxt);
            uiSmall_.DrawText(gl, valX + valW - vw - 5, curY + 3 + (18 - uiSmall_.LineHeight()) / 2,
                              vtxt, kTextBase.r, kTextBase.g, kTextBase.b, 255, false);
        }
        curY += rowH + 2;
        return changed;
    };

    // -------------------------------------------------------------------------
    // Render Active Tab Content
    // -------------------------------------------------------------------------
    int totalContentH = bodyH;

    if (activeTab_ == 0) {
        // === TAB 0: SUBTITLES ===
        setScissor(bodyX - 4, bodyY, bodyW + 6, bodyH);

        drawSection(tr(L"General", L"\u041E\u0441\u043D\u043E\u0432\u043D\u044B\u0435"));
        drawCheckbox(tr(L"Enable Subtitles", L"\u0412\u043A\u043B\u044E\u0447\u0438\u0442\u044C \u0441\u0443\u0431\u0442\u0438\u0442\u0440\u044B"), cfg.enable_subtitles);

        // Dropdown: Subtitle Language
        std::vector<std::wstring> langOpts = {
            tr(L"Auto (auto)", L"\u0410\u0432\u0442\u043E (auto)"),
            L"\u0420\u0443\u0441\u0441\u043A\u0438\u0439 (ru)",
            L"English (en)"
        };
        int langIdx = (cfg.raw_language == "ru") ? 1 : (cfg.raw_language == "en" ? 2 : 0);
        drawComboRow(1, tr(L"Subtitle Language", L"\u042F\u0437\u044B\u043A \u0441\u0443\u0431\u0442\u0438\u0442\u0440\u043E\u0432"), langOpts, langIdx);

        // Radio group: Mode
        const wchar_t* modeOpts[2] = {
            tr(L"Full (Speech + SFX)", L"\u0412\u0441\u0435 \u0437\u0432\u0443\u043A\u0438"),
            tr(L"Dialogue Only", L"\u0422\u043E\u043B\u044C\u043A\u043E \u0440\u0435\u0447\u044C")
        };
        int modeIdx = (cfg.captions_mode == "dialogue") ? 1 : 0;
        if (drawRadioRow(tr(L"Mode", L"\u0420\u0435\u0436\u0438\u043C"), modeOpts, 2, modeIdx)) {
            cfg.captions_mode = (modeIdx == 1) ? "dialogue" : "full";
            state.consoleModeOverride = cfg.captions_mode;
            if (cfg.captions_mode == "dialogue") {
                std::erase_if(state.captions, [](const core::ActiveCaption& c) { return core::IsSfxCat(c.cat); });
            }
        }

        drawSection(tr(L"Categories", L"\u041A\u0430\u0442\u0435\u0433\u043E\u0440\u0438\u0438"));
        drawCheckboxPair(tr(L"NPC Dialogue", L"\u0420\u0435\u043F\u043B\u0438\u043A\u0438 NPC"), cfg.enable_npc,
                         tr(L"VOX / Intercom", L"\u041E\u043F\u043E\u0432\u0435\u0449\u0435\u043D\u0438\u0435 (VOX)"), cfg.enable_vox);
        drawCheckboxPair(tr(L"HEV Suit Voice", L"\u041A\u043E\u0441\u0442\u044E\u043C HEV"), cfg.enable_hev,
                         tr(L"Sound Effects (SFX)", L"\u0417\u0432\u0443\u043A\u0438 \u043E\u043A\u0440\u0443\u0436\u0435\u043D\u0438\u044F (SFX)"), cfg.enable_sfx);
        drawCheckbox(tr(L"Restore Unused HEV Lines", L"\u0412\u043E\u0441\u0441\u0442\u0430\u043D\u043E\u0432\u0438\u0442\u044C \u0432\u044B\u0440\u0435\u0437\u0430\u043D\u043D\u044B\u0435 \u0444\u0440\u0430\u0437\u044B HEV"), cfg.restore_unused_hev);

        drawSection(tr(L"Distance & Filtering", L"\u0414\u0438\u0441\u0442\u0430\u043D\u0446\u0438\u044F \u0438 \u0444\u0438\u043B\u044C\u0442\u0440\u0430\u0446\u0438\u044F"));
        drawSliderFloat(tr(L"Max Distance", L"\u041C\u0430\u043A\u0441. \u0434\u0438\u0441\u0442\u0430\u043D\u0446\u0438\u044F"), cfg.max_distance, 150.0f, 2500.0f, 50.0f, L"%.0f");
        drawSliderFloat(tr(L"Min Volume", L"\u041C\u0438\u043D. \u0433\u0440\u043E\u043C\u043A\u043E\u0441\u0442\u044C"), cfg.min_volume, 0.0f, 0.50f, 0.02f, L"%.2f");
        drawCheckboxPair(tr(L"Attenuation Cutoff", L"\u0417\u0430\u0442\u0443\u0445\u0430\u043D\u0438\u0435 \u0437\u0432\u0443\u043A\u0430"), cfg.use_attenuation_cutoff,
                         tr(L"Wall Occlusion", L"\u041F\u0440\u043E\u0432\u0435\u0440\u043A\u0430 \u043F\u0440\u0435\u0433\u0440\u0430\u0434"), cfg.check_occlusion);
        drawCheckbox(tr(L"Auto WAV Duration Timing", L"\u0410\u0432\u0442\u043E-\u0434\u043B\u0438\u0442\u0435\u043B\u044C\u043D\u043E\u0441\u0442\u044C \u043F\u043E WAV"), cfg.auto_wav_timing);

        drawSection(tr(L"SFX Anti-Spam", L"\u0410\u043D\u0442\u0438-\u0441\u043F\u0430\u043C \u044D\u0444\u0444\u0435\u043A\u0442\u043E\u0432 (SFX)"));
        drawSliderFloat(tr(L"SFX Max Distance", L"\u041C\u0430\u043A\u0441. \u0434\u0438\u0441\u0442\u0430\u043D\u0446\u0438\u044F SFX"), cfg.sfx_max_distance, 100.0f, 1500.0f, 50.0f, L"%.0f");
        drawSliderFloat(tr(L"SFX Min Volume", L"\u041C\u0438\u043D. \u0433\u0440\u043E\u043C\u043A\u043E\u0441\u0442\u044C SFX"), cfg.sfx_min_volume, 0.0f, 0.80f, 0.02f, L"%.2f");
        drawSliderInt(tr(L"SFX Cooldown", L"\u041A\u0443\u043B\u0434\u0430\u0443\u043D SFX"), cfg.sfx_cooldown_ms, 200, 5000, 100, L" ms");
        drawSliderInt(tr(L"Max SFX Lines", L"\u041C\u0430\u043A\u0441. \u0441\u0442\u0440\u043E\u043A SFX"), cfg.max_sfx_captions, 1, 6, 1);

        gl.glDisable(glfont::GlApi::kScissorTest);
        totalContentH = curY - contentStartY + 8;
    } else if (activeTab_ == 1) {
        // === TAB 1: APPEARANCE & HUD ===
        setScissor(bodyX - 4, bodyY, bodyW + 6, bodyH);

        auto noteVisualEdit = [&]() {
            if (cfg.style == "default") {
                cfg.style = "custom";
                state.consoleStyleOverride = cfg.style;
            }
        };

        drawSection(tr(L"Style & Font", L"\u0421\u0442\u0438\u043B\u044C \u0438 \u0448\u0440\u0438\u0444\u0442"));
        drawCheckbox(tr(L"Live Preview Banner", L"\u0422\u0435\u0441\u0442\u043E\u0432\u0430\u044F \u043F\u043B\u0430\u0448\u043A\u0430 \u0441\u0443\u0431\u0442\u0438\u0442\u0440\u043E\u0432"), previewEnabled_);

        // Radio group: Default / Half-Life 2 / Custom
        const wchar_t* styleOpts[3] = {
            tr(L"Default", L"\u0421\u0442\u0430\u043D\u0434\u0430\u0440\u0442\u043D\u044B\u0439"),
            L"Half-Life 2",
            tr(L"Custom", L"\u0421\u0432\u043E\u0439")
        };
        int styleIdx = (cfg.style == "hl2") ? 1 : (cfg.style == "custom" ? 2 : 0);
        if (drawRadioRow(tr(L"Caption Style", L"\u0421\u0442\u0438\u043B\u044C \u0441\u0443\u0431\u0442\u0438\u0442\u0440\u043E\u0432"), styleOpts, 3, styleIdx)) {
            if (styleIdx == 0) {
                cfg.style = "default";
                cfg.font_name = "Tahoma";
                cfg.font_size = 20;
                cfg.bottom_margin_pct = 13;
                cfg.max_width_pct = 62;
                cfg.max_lines = 6;
                cfg.max_lines_per_caption = 3;
                cfg.bg_color = {0, 0, 0};
                cfg.bg_alpha = 128;
                cfg.bg_radius = 8;
            } else if (styleIdx == 1) {
                cfg.style = "hl2";
                cfg.font_name = "Tahoma";
                cfg.font_size = 20;
                cfg.bottom_margin_pct = 13;
                cfg.max_width_pct = 48;
                cfg.max_lines = 4;
                cfg.bg_color = {0, 0, 0};
                cfg.bg_alpha = 155;
                cfg.bg_radius = 8;
            } else {
                cfg.style = "custom";
            }
            state.consoleStyleOverride = cfg.style;
            state.InvalidateCaptionPagesLocked();
        }

        // Dropdown: Font Family
        std::vector<std::wstring> fontOpts;
        fontOpts.reserve(kFontChoices.size() + 1);
        int fontIdx = -1;
        for (size_t i = 0; i < kFontChoices.size(); ++i) {
            fontOpts.push_back(core::Utf8ToWide(kFontChoices[i]));
            if (subs::Config::Lower(cfg.font_name) == subs::Config::Lower(kFontChoices[i])) {
                fontIdx = static_cast<int>(i);
            }
        }
        if (fontIdx < 0) {
            fontOpts.push_back(core::Utf8ToWide(cfg.font_name));
            fontIdx = static_cast<int>(fontOpts.size() - 1);
        }
        drawComboRow(2, tr(L"Font Family", L"\u0428\u0440\u0438\u0444\u0442"), fontOpts, fontIdx);

        if (drawSliderInt(tr(L"Font Size (0 = Auto)", L"\u0420\u0430\u0437\u043C\u0435\u0440 \u0448\u0440\u0438\u0444\u0442\u0430 (0=\u0410\u0432\u0442\u043E)"), cfg.font_size, 0, 48, 1, L" px")) {
            noteVisualEdit();
            state.InvalidateCaptionPagesLocked();
        }
        if (drawSliderInt(tr(L"Bottom Margin", L"\u041E\u0442\u0441\u0442\u0443\u043F \u0441\u043D\u0438\u0437\u0443"), cfg.bottom_margin_pct, 2, 45, 1, L"%")) {
            noteVisualEdit();
        }
        if (drawSliderInt(tr(L"Max Box Width", L"\u041C\u0430\u043A\u0441. \u0448\u0438\u0440\u0438\u043D\u0430"), cfg.max_width_pct, 20, 95, 2, L"%")) {
            noteVisualEdit();
            state.InvalidateCaptionPagesLocked();
        }
        if (drawSliderInt(tr(L"Max Visible Lines", L"\u041C\u0430\u043A\u0441. \u0441\u0442\u0440\u043E\u043A \u043D\u0430 \u044D\u043A\u0440\u0430\u043D\u0435"), cfg.max_lines, 1, 10, 1)) {
            noteVisualEdit();
        }
        if (drawSliderInt(tr(L"Lines per Caption", L"\u0421\u0442\u0440\u043E\u043A \u043D\u0430 \u0440\u0435\u043F\u043B\u0438\u043A\u0443 (0=\u221E)"), cfg.max_lines_per_caption, 0, 10, 1)) {
            noteVisualEdit();
            state.InvalidateCaptionPagesLocked();
        }

        drawSection(tr(L"Background Box", L"\u041F\u043B\u0430\u0448\u043A\u0430 \u0438 \u0444\u043E\u043D"));
        if (drawSliderInt(tr(L"Background Opacity", L"\u041F\u0440\u043E\u0437\u0440\u0430\u0447\u043D\u043E\u0441\u0442\u044C \u0444\u043E\u043D\u0430"), cfg.bg_alpha, 0, 255, 1)) {
            noteVisualEdit();
        }
        if (drawSliderInt(tr(L"Corner Radius", L"\u0421\u043A\u0440\u0443\u0433\u043B\u0435\u043D\u0438\u0435 \u0443\u0433\u043B\u043E\u0432"), cfg.bg_radius, 0, 24, 1, L" px")) {
            noteVisualEdit();
        }
        {
            const int rowH = 20;
            if (isRowVisible(curY, rowH)) {
                uiSmall_.DrawText(gl, bodyX, curY + 2,
                                  tr(L"Background Color (RGB)", L"\u0426\u0432\u0435\u0442 \u0444\u043E\u043D\u0430 (RGB)"),
                                  kTextDim.r, kTextDim.g, kTextDim.b, 255, false);
                DrawBevelSunken(gl, ctrlColX, curY + 1, 44, 16,
                                Color4{static_cast<uint8_t>(cfg.bg_color.r),
                                       static_cast<uint8_t>(cfg.bg_color.g),
                                       static_cast<uint8_t>(cfg.bg_color.b), 255});
            }
            curY += rowH + 2;
        }
        if (drawSliderInt(L"  R", cfg.bg_color.r, 0, 255, 5)) noteVisualEdit();
        if (drawSliderInt(L"  G", cfg.bg_color.g, 0, 255, 5)) noteVisualEdit();
        if (drawSliderInt(L"  B", cfg.bg_color.b, 0, 255, 5)) noteVisualEdit();

        drawSection(tr(L"HUD", L"HUD"));
        if (drawSliderFloat(tr(L"HUD Scale", L"\u041C\u0430\u0441\u0448\u0442\u0430\u0431 HUD"), cfg.hud_scale, 1.0f, 2.5f, 0.1f, L"%.1fx")) {
            if (cfg.hud_scale > 1.01f) actionHudHooksNeeded = true;
        }
        drawCheckbox(tr(L"Compact Armor HUD", L"\u041A\u043E\u043C\u043F\u0430\u043A\u0442\u043D\u044B\u0439 HUD \u0431\u0440\u043E\u043D\u0438"), cfg.hud_compact_armor);
        if (cfg.hud_compact_armor) actionHudHooksNeeded = true;

        gl.glDisable(glfont::GlApi::kScissorTest);
        totalContentH = curY - contentStartY + 8;
    } else {
        // === TAB 2: AUDIO LOG ===
        int topY = bodyY;

        // Top bar: Debug log checkbox + count | [Reload (F10)] [Clear]
        {
            const int rowH = 22;
            if (drawCheckboxAt(bodyX, topY, 210, tr(L"Write subtitles_debug.log", L"\u041F\u0438\u0441\u0430\u0442\u044C subtitles_debug.log"), cfg.debug_log)) {
                state.consoleDebugOverride = cfg.debug_log;
                updateLogCtx = true;
                logCtxEnabled = cfg.debug_log;
                logCtxExeDir = state.exeDir;
            }
            std::wstring cntTxt = L"(" + std::to_wstring(state.recentAudio.size()) + L")";
            uiSmall_.DrawText(gl, bodyX + 214, topY + 4, cntTxt, kTextDim.r, kTextDim.g, kTextDim.b, 255, false);

            const wchar_t* clrLbl = tr(L"Clear", L"\u041E\u0447\u0438\u0441\u0442\u0438\u0442\u044C");
            int clrW = uiSmall_.MeasureWidth(gl, clrLbl) + 18;
            int clrX = bodyX + bodyW - clrW;
            if (drawVguiButton(clrX, topY, clrW, rowH, clrLbl, false, allowBodyClicks, uiSmall_)) {
                state.recentAudio.clear();
                scrollY_[2] = 0.0f;
            }

            const wchar_t* relLbl = tr(L"Reload (F10)", L"\u041F\u0435\u0440\u0435\u0437\u0430\u0433\u0440\u0443\u0437\u0438\u0442\u044C (F10)");
            int relW = uiSmall_.MeasureWidth(gl, relLbl) + 18;
            int relX = clrX - relW - 6;
            if (drawVguiButton(relX, topY, relW, rowH, relLbl, false, allowBodyClicks, uiSmall_)) {
                actionReload = true;
            }
            topY += rowH + 6;
        }

        // Second bar: Filter pills + Search sunken edit
        {
            const int rowH = 22;
            const wchar_t* fltLbls[4] = {
                tr(L"All", L"\u0412\u0441\u0435"),
                L"OK",
                tr(L"Skip", L"\u0424\u0438\u043B\u044C\u0442\u0440"),
                tr(L"Miss", L"\u041D\u0435\u0442")
            };
            int fx = bodyX;
            for (int f = 0; f < 4; ++f) {
                int fw = uiSmall_.MeasureWidth(gl, fltLbls[f]) + 16;
                bool sel = (audioFilter_ == f);
                bool hov = allowBodyClicks && Hit(input.mouseX, input.mouseY, fx, topY, fw, rowH);
                if (sel) {
                    DrawBevelRaised(gl, fx, topY, fw, rowH, kSelectionBg);
                } else {
                    DrawBevelSunken(gl, fx, topY, fw, rowH, hov ? kControlBg : kWindowBg);
                }
                Color4 tc = sel ? kTextBright : (hov ? kTextBase : kTextDim);
                uiSmall_.DrawText(gl, fx + 8, topY + (rowH - uiSmall_.LineHeight()) / 2,
                                  fltLbls[f], tc.r, tc.g, tc.b, 255, false);
                if (hov && input.mousePressed) {
                    audioFilter_ = f;
                    scrollY_[2] = 0.0f;
                }
                fx += fw + 4;
            }

            int sx = fx + 6;
            int sw = std::max(100, (bodyX + bodyW) - sx);
            bool hovS = allowBodyClicks && Hit(input.mouseX, input.mouseY, sx, topY, sw, rowH);
            if (input.mousePressed && openComboId_ == 0) {
                searchFocused_ = hovS;
            }
            if (searchFocused_) {
                if (input.backspacePressed && !audioSearch_.empty()) {
                    audioSearch_.pop_back();
                    scrollY_[2] = 0.0f;
                }
                if (!input.typedChars.empty()) {
                    for (wchar_t ch : input.typedChars) {
                        if (audioSearch_.size() < 48) audioSearch_.push_back(ch);
                    }
                    scrollY_[2] = 0.0f;
                }
            }
            DrawBevelSunken(gl, sx, topY, sw, rowH, kWindowBg);
            if (searchFocused_) DrawRectOutline(gl, sx + 1, topY + 1, sw - 2, rowH - 2, kTextGold);
            if (audioSearch_.empty() && !searchFocused_) {
                uiSmall_.DrawText(gl, sx + 6, topY + (rowH - uiSmall_.LineHeight()) / 2,
                                  tr(L"Search key or text...", L"\u041F\u043E\u0438\u0441\u043A \u043A\u043B\u044E\u0447\u0430 \u0438\u043B\u0438 \u0442\u0435\u043A\u0441\u0442\u0430..."),
                                  kTextDim.r, kTextDim.g, kTextDim.b, 255, false);
            } else {
                std::wstring shown = audioSearch_;
                if (searchFocused_ && ((GetTickCount64() / 500) % 2 == 0)) shown.push_back(L'|');
                shown = TruncateToWidth(gl, uiSmall_, shown, sw - 12);
                uiSmall_.DrawText(gl, sx + 6, topY + (rowH - uiSmall_.LineHeight()) / 2,
                                  shown, kTextBright.r, kTextBright.g, kTextBright.b, 255, false);
            }
            topY += rowH + 6;
        }

        // Filter entries
        std::wstring qLower = ToLowerWide(audioSearch_);
        std::vector<size_t> visible;
        visible.reserve(state.recentAudio.size());
        for (size_t i = 0; i < state.recentAudio.size(); ++i) {
            const auto& e = state.recentAudio[i];
            if (audioFilter_ == 1 && e.status != core::AudioLogStatus::Matched) continue;
            if (audioFilter_ == 2 && e.status != core::AudioLogStatus::Skipped) continue;
            if (audioFilter_ == 3 && e.status != core::AudioLogStatus::Missed) continue;
            if (!qLower.empty()) {
                std::wstring kLow = ToLowerWide(core::Utf8ToWide(e.normKey.empty() ? e.rawName : e.normKey));
                std::wstring dLow = ToLowerWide(core::Utf8ToWide(e.detail));
                if (!kLow.contains(qLower) && !dLow.contains(qLower)) continue;
            }
            visible.push_back(i);
        }

        const int inspectorH = 38;
        const int hdrH = 20;
        const int tblX = bodyX;
        const int tblY = topY;
        const int tblW = bodyW;
        const int tblBodyY = tblY + hdrH;
        const int tblBodyH = std::max(60, (bodyY + bodyH) - tblBodyY - inspectorH - 6);

        const int c1W = tblW * 38 / 100;
        const int c2W = 52;
        const int c3W = 86;
        const int c4W = std::max(60, tblW - c1W - c2W - c3W);

        // VGUI2 ListView header
        DrawBevelRaised(gl, tblX, tblY, tblW, hdrH, kControlBg);
        DrawRect(gl, tblX + c1W, tblY + 1, 1, hdrH - 2, kBorderDark);
        DrawRect(gl, tblX + c1W + c2W, tblY + 1, 1, hdrH - 2, kBorderDark);
        DrawRect(gl, tblX + c1W + c2W + c3W, tblY + 1, 1, hdrH - 2, kBorderDark);
        uiSmall_.DrawText(gl, tblX + 6, tblY + 3, tr(L"Sound Key", L"\u041A\u043B\u044E\u0447"), kTextGold.r, kTextGold.g, kTextGold.b, 255, false);
        uiSmall_.DrawText(gl, tblX + c1W + 4, tblY + 3, tr(L"State", L"\u0421\u0442\u0430\u0442\u0443\u0441"), kTextGold.r, kTextGold.g, kTextGold.b, 255, false);
        uiSmall_.DrawText(gl, tblX + c1W + c2W + 4, tblY + 3, tr(L"Dist / Vol", L"\u0414\u0438\u0441\u0442 / \u0413\u0440"), kTextGold.r, kTextGold.g, kTextGold.b, 255, false);
        uiSmall_.DrawText(gl, tblX + c1W + c2W + c3W + 4, tblY + 3, tr(L"Text / Reason", L"\u0422\u0435\u043A\u0441\u0442 / \u041F\u0440\u0438\u0447\u0438\u043D\u0430"), kTextGold.r, kTextGold.g, kTextGold.b, 255, false);

        DrawBevelSunken(gl, tblX, tblBodyY, tblW, tblBodyH, kWindowBg);

        const int rowH = 20;
        totalContentH = static_cast<int>(visible.size()) * rowH;
        const float maxTblScroll = std::max(0.0f, static_cast<float>(totalContentH - tblBodyH));
        scrollY_[2] = std::clamp(scrollY_[2], 0.0f, maxTblScroll);

        setScissor(tblX + 1, tblBodyY + 1, tblW - 2, tblBodyH - 2);
        const core::AudioLogEntry* hoveredEntry = nullptr;
        int startIdx = std::max(0, static_cast<int>(scrollY_[2]) / rowH);
        int endIdx = std::min(static_cast<int>(visible.size()), startIdx + tblBodyH / rowH + 2);
        for (int r = startIdx; r < endIdx; ++r) {
            const auto& e = state.recentAudio[visible[r]];
            int ry = tblBodyY + r * rowH - static_cast<int>(scrollY_[2]);
            bool hov = allowBodyClicks && Hit(input.mouseX, input.mouseY, tblX, tblBodyY, tblW, tblBodyH) &&
                       Hit(input.mouseX, input.mouseY, tblX, ry, tblW, rowH);
            if (hov) {
                DrawRect(gl, tblX + 1, ry, tblW - 2, rowH, kSelectionBg);
                hoveredEntry = &e;
            } else if ((r & 1) != 0) {
                DrawRect(gl, tblX + 1, ry, tblW - 2, rowH, kRowAlt);
            }

            Color4 mainC = hov ? kTextBright : kTextBase;
            Color4 dimC  = hov ? kTextBright : kTextDim;
            std::wstring keyW = TruncateToWidth(gl, uiSmall_, core::Utf8ToWide(e.normKey.empty() ? e.rawName : e.normKey), c1W - 10);
            uiSmall_.DrawText(gl, tblX + 6, ry + 3, keyW, mainC.r, mainC.g, mainC.b, 255, false);

            const wchar_t* stTxt = (e.status == core::AudioLogStatus::Matched) ? L"OK"
                                 : (e.status == core::AudioLogStatus::Skipped ? L"SKIP" : L"MISS");
            Color4 stCol = hov ? kTextBright
                         : ((e.status == core::AudioLogStatus::Matched) ? kStatusOk
                            : (e.status == core::AudioLogStatus::Skipped ? kStatusSkip : kStatusMiss));
            uiSmall_.DrawText(gl, tblX + c1W + 4, ry + 3, stTxt, stCol.r, stCol.g, stCol.b, 255, false);

            wchar_t dvBuf[32];
            std::swprintf(dvBuf, 32, L"%.0f / %.2f", static_cast<double>(e.dist), static_cast<double>(e.vol));
            uiSmall_.DrawText(gl, tblX + c1W + c2W + 4, ry + 3, dvBuf, dimC.r, dimC.g, dimC.b, 255, false);

            std::wstring detW = TruncateToWidth(gl, uiSmall_, core::Utf8ToWide(e.detail), c4W - 10);
            uiSmall_.DrawText(gl, tblX + c1W + c2W + c3W + 4, ry + 3, detW, mainC.r, mainC.g, mainC.b, 255, false);
        }
        gl.glDisable(glfont::GlApi::kScissorTest);

        // Sunken inspector strip
        const int insY = tblBodyY + tblBodyH + 5;
        DrawBevelSunken(gl, tblX, insY, tblW, inspectorH, kWindowBg);
        if (hoveredEntry) {
            wchar_t meta[160];
            std::swprintf(meta, 160, L"raw=%ls  |  dist=%.0f  vol=%.2f  occ=%.2f  dur=%ums",
                          core::Utf8ToWide(hoveredEntry->rawName).c_str(),
                          static_cast<double>(hoveredEntry->dist),
                          static_cast<double>(hoveredEntry->vol),
                          static_cast<double>(hoveredEntry->occ),
                          hoveredEntry->durMs);
            uiSmall_.DrawText(gl, tblX + 6, insY + 3, TruncateToWidth(gl, uiSmall_, meta, tblW - 12),
                              kTextGold.r, kTextGold.g, kTextGold.b, 255, false);
            uiSmall_.DrawText(gl, tblX + 6, insY + 19,
                              TruncateToWidth(gl, uiSmall_, core::Utf8ToWide(hoveredEntry->detail), tblW - 12),
                              kTextBase.r, kTextBase.g, kTextBase.b, 255, false);
        } else {
            uiSmall_.DrawText(gl, tblX + 6, insY + 11,
                              tr(L"Hover any row to inspect full sound path, volume, occlusion & text.",
                                 L"\u041D\u0430\u0432\u0435\u0434\u0438\u0442\u0435 \u043D\u0430 \u0441\u0442\u0440\u043E\u043A\u0443 \u0434\u043B\u044F \u043F\u0440\u043E\u0441\u043C\u043E\u0442\u0440\u0430 \u043F\u043E\u043B\u043D\u043E\u0433\u043E \u043F\u0443\u0442\u0438, \u0433\u0440\u043E\u043C\u043A\u043E\u0441\u0442\u0438 \u0438 \u0442\u0435\u043A\u0441\u0442\u0430."),
                              kTextDim.r, kTextDim.g, kTextDim.b, 255, false);
        }
    }

    // -------------------------------------------------------------------------
    // Classic VGUI2 Scrollbar (track + ▲/▼ buttons + raised thumb)
    // -------------------------------------------------------------------------
    {
        const int viewH = (activeTab_ == 2) ? std::max(60, bodyH - 110) : bodyH;
        const float maxScroll = std::max(0.0f, static_cast<float>(totalContentH - viewH));
        if (mouseInBody && openComboId_ == 0 && input.wheelDelta != 0.0f) {
            scrollY_[activeTab_] = std::clamp(scrollY_[activeTab_] - input.wheelDelta * 36.0f, 0.0f, maxScroll);
        } else {
            scrollY_[activeTab_] = std::clamp(scrollY_[activeTab_], 0.0f, maxScroll);
        }

        DrawRect(gl, sbX, sbY, sbW, sbH, kControlDarkBg);
        DrawRect(gl, sbX, sbY, 1, sbH, kBorderDark);

        const int arrowH = 14;
        const bool canScroll = (maxScroll > 0.0f);
        const bool hovUp = allowBodyClicks && Hit(input.mouseX, input.mouseY, sbX, sbY, sbW, arrowH);
        const bool hovDn = allowBodyClicks && Hit(input.mouseX, input.mouseY, sbX, sbY + sbH - arrowH, sbW, arrowH);
        DrawBevelRaised(gl, sbX, sbY, sbW, arrowH, hovUp ? kControlHover : kControlBg);
        DrawSmallArrow(gl, sbX + sbW / 2, sbY + arrowH / 2, false, hovUp ? kTextBright : kTextDim);
        DrawBevelRaised(gl, sbX, sbY + sbH - arrowH, sbW, arrowH, hovDn ? kControlHover : kControlBg);
        DrawSmallArrow(gl, sbX + sbW / 2, sbY + sbH - arrowH / 2, true, hovDn ? kTextBright : kTextDim);
        if (canScroll && hovUp && input.mousePressed) scrollY_[activeTab_] = std::max(0.0f, scrollY_[activeTab_] - 36.0f);
        if (canScroll && hovDn && input.mousePressed) scrollY_[activeTab_] = std::min(maxScroll, scrollY_[activeTab_] + 36.0f);

        const int trackY = sbY + arrowH + 1;
        const int trackH = std::max(16, sbH - arrowH * 2 - 2);
        if (canScroll) {
            int thumbH = std::max(24, static_cast<int>(static_cast<float>(trackH) *
                                                       (static_cast<float>(viewH) / static_cast<float>(totalContentH))));
            int thumbY = trackY + static_cast<int>((scrollY_[activeTab_] / maxScroll) * static_cast<float>(trackH - thumbH));
            bool hovThumb = allowBodyClicks && Hit(input.mouseX, input.mouseY, sbX, thumbY, sbW, thumbH);
            if (hovThumb && input.mousePressed) {
                draggingScroll_ = true;
                scrollDragGrabY_ = static_cast<int>(input.mouseY) - thumbY;
            }
            if (draggingScroll_ && input.mouseDown) {
                float norm = std::clamp(static_cast<float>(static_cast<int>(input.mouseY) - scrollDragGrabY_ - trackY) /
                                        static_cast<float>(std::max(1, trackH - thumbH)), 0.0f, 1.0f);
                scrollY_[activeTab_] = norm * maxScroll;
            }
            DrawBevelRaised(gl, sbX, thumbY, sbW, thumbH, (draggingScroll_ || hovThumb) ? kControlHover : kControlBg);
        }
    }

    // -------------------------------------------------------------------------
    // Native Half-Life Options Footer: [Defaults]  ...  [OK] [Cancel] [Apply]
    // -------------------------------------------------------------------------
    const int footY = winY_ + winH_ - kFooterH + 6;
    const int btnH = 24;

    const wchar_t* defLbl = tr(L"Defaults", L"\u041F\u043E \u0443\u043C\u043E\u043B\u0447\u0430\u043D\u0438\u044E");
    int defW = std::max(96, uiFont_.MeasureWidth(gl, defLbl) + 22);
    if (drawVguiButton(pageX, footY, defW, btnH, defLbl, false, allowChromeClick, uiFont_)) {
        std::string oldLang = cfg.language;
        std::string oldSubPat = cfg.subtitles_pattern;
        std::string oldTitlePat = cfg.titles_pattern;
        cfg.ResetToDefaults(state.activeGameDir);
        dirty_ = true;
        state.consoleStyleOverride.reset();
        state.consoleModeOverride.reset();
        state.consoleDebugOverride.reset();
        state.InvalidateCaptionPagesLocked();
        if (cfg.language != oldLang || cfg.subtitles_pattern != oldSubPat || cfg.titles_pattern != oldTitlePat) {
            actionLangChanged = true;
        }
        if (cfg.hud_scale > 1.01f || cfg.hud_compact_armor) {
            actionHudHooksNeeded = true;
        }
        updateLogCtx = true;
        logCtxEnabled = cfg.debug_log;
        logCtxExeDir = state.exeDir;
        bool isRu = cfg.IsUiRussian();
        state.SetToastLocked(
            isRu ? L"HLCC: \u0421\u0431\u0440\u043E\u0448\u0435\u043D\u043E \u043F\u043E \u0443\u043C\u043E\u043B\u0447\u0430\u043D\u0438\u044E (\u043D\u0430\u0436\u043C\u0438\u0442\u0435 \u00AB\u041E\u041A\u00BB \u0438\u043B\u0438 \u00AB\u041F\u0440\u0438\u043C\u0435\u043D\u0438\u0442\u044C\u00BB)"
                 : L"HLCC: Defaults restored (click OK or Apply to save)");
    }

    const int gap = 6;
    const int applyW  = 88;
    const int cancelW = 84;
    const int okW     = 84;
    const int applyX  = pageX + pageW - applyW - 6;
    const int cancelX = applyX - gap - cancelW;
    const int okX     = cancelX - gap - okW;

    if (drawVguiButton(okX, footY, okW, btnH, tr(L"OK", L"\u041E\u041A"), true, allowChromeClick, uiFont_)) {
        actionSave = true;
        actionCloseAfterSave = true;
    }
    if (drawVguiButton(cancelX, footY, cancelW, btnH, tr(L"Cancel", L"\u041E\u0442\u043C\u0435\u043D\u0430"), false, allowChromeClick, uiFont_)) {
        actionCancel = true;
    }
    if (drawVguiButton(applyX, footY, applyW, btnH, tr(L"Apply", L"\u041F\u0440\u0438\u043C\u0435\u043D\u0438\u0442\u044C"), false, allowChromeClick, uiFont_)) {
        actionSave = true;
    }

    // Bottom-right VGUI2 resize grip
    DrawResizeGrip(gl, winX_ + winW_, winY_ + winH_, resizingMask_ != 0 || hoverResizeMask != 0);

    // -------------------------------------------------------------------------
    // Deferred ComboBox Dropdown Popup (unclipped, rendered on top of everything)
    // -------------------------------------------------------------------------
    if (deferredDropdown.id != 0 && !deferredDropdown.labels.empty()) {
        const int itemH = 21;
        const int popH = static_cast<int>(deferredDropdown.labels.size()) * itemH + 2;
        int popY = deferredDropdown.y;
        if (popY + popH > winY_ + winH_ - 6) {
            popY = std::max(winY_ + 6, deferredDropdown.y - 22 - popH);
        }
        DrawRect(gl, deferredDropdown.x + 3, popY + 3, deferredDropdown.w, popH, Color4{0, 0, 0, 110});
        DrawBevelRaised(gl, deferredDropdown.x, popY, deferredDropdown.w, popH, kControlBg);

        bool clickedOption = false;
        for (int i = 0; i < static_cast<int>(deferredDropdown.labels.size()); ++i) {
            int oy = popY + 1 + i * itemH;
            bool sel = (i == deferredDropdown.selectedIdx);
            bool hov = Hit(input.mouseX, input.mouseY, deferredDropdown.x + 1, oy, deferredDropdown.w - 2, itemH);
            if (hov) {
                DrawRect(gl, deferredDropdown.x + 1, oy, deferredDropdown.w - 2, itemH, kSelectionBg);
            }
            Color4 tc = hov ? kTextBright : (sel ? kTextGold : kTextBase);
            auto& fnt = sel ? uiBold_ : uiFont_;
            fnt.DrawText(gl, deferredDropdown.x + 7, oy + (itemH - fnt.LineHeight()) / 2,
                         deferredDropdown.labels[i], tc.r, tc.g, tc.b, 255, false);

            if (hov && input.mousePressed) {
                clickedOption = true;
                if (!sel) {
                    if (deferredDropdown.id == 1) {
                        cfg.ApplyLanguage(i == 1 ? "ru" : (i == 2 ? "en" : "auto"));
                        dirty_ = true;
                        actionLangChanged = true;
                    } else if (deferredDropdown.id == 2 && i < static_cast<int>(kFontChoices.size())) {
                        cfg.font_name = kFontChoices[i];
                        if (cfg.style == "default") {
                            cfg.style = "custom";
                            state.consoleStyleOverride = cfg.style;
                        }
                        dirty_ = true;
                        state.InvalidateCaptionPagesLocked();
                    }
                }
                openComboId_ = 0;
            }
        }
        if (input.mousePressed && !clickedOption && !dropdownTriggerClicked) {
            openComboId_ = 0;
        }
    }

    ReleaseSRWLockExclusive(&state.lock);

    if (input.drawSoftwareCursor) {
        DrawSoftwareCursor(gl, input.mouseX, input.mouseY);
    }

    gl.glMatrixMode(glfont::GlApi::kTexture);
    gl.glPopMatrix();
    gl.glMatrixMode(glfont::GlApi::kModelview);
    gl.glPopMatrix();
    gl.glMatrixMode(glfont::GlApi::kProjection);
    gl.glPopMatrix();

    gl.glPopClientAttrib();
    gl.glPopAttrib();
    if (prevProg != 0 && gl.glUseProgram) gl.glUseProgram(static_cast<glfont::GlApi::GLuint>(prevProg));

    // Execute deferred actions strictly off-lock!
    if (updateLogCtx) {
        core::SetLogContext(logCtxEnabled, logCtxExeDir);
    }
    if (actionHudHooksNeeded && cb.onHudHooksNeeded) {
        cb.onHudHooksNeeded();
    }
    if (actionLangChanged && cb.onLanguageChanged) {
        cb.onLanguageChanged();
    }
    if (actionSave) {
        bool ok = state.SaveIniToDisk();
        if (ok) dirty_ = false;
        AcquireSRWLockExclusive(&state.lock);
        bool isRu = state.cfg.IsUiRussian();
        state.SetToastLocked(
            ok ? (isRu ? L"HLCC: \u041D\u0430\u0441\u0442\u0440\u043E\u0439\u043A\u0438 \u0441\u043E\u0445\u0440\u0430\u043D\u0435\u043D\u044B" : L"HLCC: Settings saved")
               : (isRu ? L"HLCC: \u041E\u0448\u0438\u0431\u043A\u0430 \u0441\u043E\u0445\u0440\u0430\u043D\u0435\u043D\u0438\u044F subtitles.ini" : L"HLCC: Failed to save subtitles.ini"));
        ReleaseSRWLockExclusive(&state.lock);
        if (actionCloseAfterSave) {
            SetOpen(false);
        }
    } else if (actionCancel) {
        bool wasDirty = dirty_;
        dirty_ = false;
        SetOpen(false);
        if (wasDirty && cb.onRevert) {
            cb.onRevert();
        }
    } else if (actionReload && cb.onReload) {
        dirty_ = false;
        cb.onReload();
    }
}

} // namespace render
