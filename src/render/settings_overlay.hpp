#pragma once

/**
 * @file settings_overlay.hpp
 * @brief Zero-dependency OpenGL 1.x F8 in-game settings & diagnostics overlay.
 *
 * Styled after Half-Life's native VGUI2 TrackerScheme.res system windows
 * (#4C5844 olive-green, 1px 3D bevels, #C4B550 gold accents, PropertySheet tabs,
 * ComboBox dropdowns, radio groups, and classic OK / Cancel / Apply footer).
 */

#include <functional>
#include <string>

#include "core/caption_state.hpp"
#include "render/gl_font.hpp"
#include "render/ui_input.hpp"

namespace render {

struct SettingsCallbacks {
    std::function<void()> onReload;
    std::function<void()> onRevert;
    std::function<void()> onLanguageChanged;
    std::function<void()> onHudHooksNeeded;
};

class SettingsOverlay {
public:
    bool IsOpen() const noexcept { return open_; }
    void SetOpen(bool open) noexcept {
        if (open && !open_) {
            dirty_ = false;
        }
        open_ = open;
        if (!open_) {
            draggingWin_ = false;
            draggingScroll_ = false;
            resizingMask_ = 0;
            activeSliderId_ = 0;
            openComboId_ = 0;
            searchFocused_ = false;
        }
    }
    void Toggle() noexcept { SetOpen(!open_); }

    bool PreviewEnabled() const noexcept { return open_ && previewEnabled_; }

    void InvalidateFonts() noexcept {
        uiFont_.Invalidate();
        uiBold_.Invalidate();
        uiSmall_.Invalidate();
    }

    // Renders the interactive F8 VGUI2 settings window when open.
    void Render(glfont::GlApi& gl, core::CaptionState& state, int screenW, int screenH,
                const UiInput& input, const SettingsCallbacks& cb);

private:
    bool open_ = false;
    bool dirty_ = false;
    bool previewEnabled_ = true;
    int activeTab_ = 0; // 0 = Subtitles, 1 = Appearance & HUD, 2 = Audio Log

    bool posInitialized_ = false;
    int winX_ = 80;
    int winY_ = 60;
    int winW_ = 640;
    int winH_ = 490;
    bool draggingWin_ = false;
    int dragOffX_ = 0;
    int dragOffY_ = 0;
    int resizingMask_ = 0; // bit 0 = right edge, bit 1 = bottom edge
    int resizeStartMouseX_ = 0;
    int resizeStartMouseY_ = 0;
    int resizeStartW_ = 640;
    int resizeStartH_ = 490;

    float scrollY_[3] = {0.0f, 0.0f, 0.0f};
    bool draggingScroll_ = false;
    int scrollDragGrabY_ = 0;
    int activeSliderId_ = 0;
    int openComboId_ = 0; // 0 = none, 1 = language, 2 = font

    // Audio log tab state
    int audioFilter_ = 0; // 0 = All, 1 = OK, 2 = Skip, 3 = Miss
    std::wstring audioSearch_;
    bool searchFocused_ = false;

    glfont::FontAtlas uiFont_;
    glfont::FontAtlas uiBold_;
    glfont::FontAtlas uiSmall_;
};

} // namespace render
