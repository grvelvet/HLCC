#pragma once

/**
 * @file input_capture.hpp
 * @brief Win32/SDL2 mouse and keyboard capture for the in-game F8 settings overlay.
 */

#include <windows.h>

#include "render/ui_input.hpp"

namespace goldsrc::input_capture {

// Lazily installs user32 hooks (safe to call on render thread; never call in DllMain).
void EnsureHooks();

// Enables or disables exclusive overlay input capture for the active game HWND.
void SetCaptured(bool captured, HWND hwnd);

bool IsCaptured() noexcept;

// Checks hardware key state bypassing our own hooks, only when the game window is focused.
bool IsRealKeyDown(int vk, HWND hwnd) noexcept;

// Collects mouse/wheel/keyboard state for the current overlay frame.
render::UiInput PollFrameInput(HWND hwnd, int screenW, int screenH);

// Stops intercepting calls during DLL unload / process exit.
void Shutdown(bool processTerminating) noexcept;

} // namespace goldsrc::input_capture
