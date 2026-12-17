#pragma once

/**
 * @file input_capture_logic.hpp
 * @brief Pure (Win32-free) virtual mouse and cursor-owner logic for the F8 overlay.
 *
 * Ported from RetroCC; kept header-only so tests/core_tests.cpp can verify it directly.
 */

#include <algorithm>
#include <cmath>
#include <string_view>

namespace core::input_capture {

enum class CursorMode { Auto, System, Software };
enum class CursorOwner { System, Software };

constexpr CursorMode ParseCursorMode(std::string_view v) noexcept {
    if (v == "system") return CursorMode::System;
    if (v == "software") return CursorMode::Software;
    return CursorMode::Auto;
}

class VirtualMouse {
public:
    void Reset(float x, float y) noexcept {
        x_ = x;
        y_ = y;
        Clamp();
        wheel_ = 0.0f;
        motion_ = 0.0f;
    }

    void SetBounds(float w, float h) noexcept {
        if (w > 0.0f && h > 0.0f) {
            w_ = w;
            h_ = h;
            Clamp();
        }
    }

    void SyncPosition(float x, float y) noexcept {
        x_ = x;
        y_ = y;
        Clamp();
    }

    void AddDelta(float dx, float dy) noexcept {
        if (dx == 0.0f && dy == 0.0f) return;
        x_ += dx;
        y_ += dy;
        Clamp();
        motion_ += std::abs(dx) + std::abs(dy);
    }

    void AddWheel(float notches) noexcept { wheel_ += notches; }

    float TakeWheel() noexcept {
        const float w = wheel_;
        wheel_ = 0.0f;
        return w;
    }

    float TakeMotion() noexcept {
        const float m = motion_;
        motion_ = 0.0f;
        return m;
    }

    float X() const noexcept { return x_; }
    float Y() const noexcept { return y_; }
    float Width() const noexcept { return w_; }
    float Height() const noexcept { return h_; }

private:
    void Clamp() noexcept {
        x_ = std::clamp(x_, 0.0f, std::max(0.0f, w_ - 1.0f));
        y_ = std::clamp(y_, 0.0f, std::max(0.0f, h_ - 1.0f));
    }

    float x_{0.0f};
    float y_{0.0f};
    float w_{1280.0f};
    float h_{720.0f};
    float wheel_{0.0f};
    float motion_{0.0f};
};

// Decides who draws the cursor and where the overlay pointer comes from:
// tracks hardware Win32 cursor while it moves, switching to software cursor +
// relative Raw Input deltas if the game freezes the OS cursor away from screen edges.
class CursorModeResolver {
public:
    static constexpr float kSwitchMotionPx = 64.0f;

    explicit CursorModeResolver(CursorMode mode = CursorMode::Auto) noexcept { Configure(mode); }

    void Configure(CursorMode mode) noexcept {
        mode_ = mode;
        Reset();
    }

    void Reset() noexcept {
        systemTracks_ = true;
        stillMotion_ = 0.0f;
        owner_ = (mode_ == CursorMode::Software) ? CursorOwner::Software : CursorOwner::System;
    }

    CursorOwner Update(bool systemMoved, bool systemVisible, bool systemAtEdge, float relativeMotion) noexcept {
        if (systemMoved) {
            systemTracks_ = true;
            stillMotion_ = 0.0f;
        } else if (!systemAtEdge && relativeMotion > 0.0f) {
            stillMotion_ += relativeMotion;
            if (stillMotion_ >= kSwitchMotionPx) systemTracks_ = false;
        }

        switch (mode_) {
            case CursorMode::System:   owner_ = CursorOwner::System; break;
            case CursorMode::Software: owner_ = CursorOwner::Software; break;
            default:
                owner_ = (systemVisible && systemTracks_) ? CursorOwner::System : CursorOwner::Software;
                break;
        }
        return owner_;
    }

    CursorMode Mode() const noexcept { return mode_; }
    CursorOwner Owner() const noexcept { return owner_; }
    bool SystemTracks() const noexcept { return systemTracks_; }

private:
    CursorMode mode_{CursorMode::Auto};
    CursorOwner owner_{CursorOwner::System};
    bool systemTracks_{true};
    float stillMotion_{0.0f};
};

} // namespace core::input_capture
