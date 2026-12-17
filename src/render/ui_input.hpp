#pragma once

/**
 * @file ui_input.hpp
 * @brief Platform-agnostic per-frame input snapshot consumed by SettingsOverlay.
 */

#include <string>

namespace render {

struct UiInput {
    float mouseX = 0.0f;
    float mouseY = 0.0f;
    bool mouseDown = false;
    bool mousePressed = false;
    bool mouseReleased = false;
    float wheelDelta = 0.0f; // positive = scroll up, negative = scroll down
    bool drawSoftwareCursor = false;
    bool escPressed = false;
    bool backspacePressed = false;
    std::wstring typedChars;
};

} // namespace render
