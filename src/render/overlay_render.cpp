#include "render/overlay_render.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include "core/log.hpp"
#include "core/text_layout.hpp"

namespace render {

namespace {
struct SrwExclusiveGuard {
    SRWLOCK* lock;
    explicit SrwExclusiveGuard(SRWLOCK& l) : lock(&l) { AcquireSRWLockExclusive(lock); }
    ~SrwExclusiveGuard() { ReleaseSRWLockExclusive(lock); }
};
} // namespace

void OverlayRenderer::InvalidateFonts() noexcept {
    atlas_.Invalidate();
    voxAtlas_.Invalidate();
    speakerAtlas_.Invalidate();
    titleAtlas_.Invalidate();
}

void OverlayRenderer::DrawActiveTitles(glfont::GlApi& gl, core::CaptionState& state,
                                       int screenW, int screenH, int fontH) {
    ULONGLONG nowMs = state.gameMs;
    int lineStep = fontH + 4;
    for (size_t idx = 0; idx < state.activeTitles.size(); ) {
        const auto& at = state.activeTitles[idx];
        ULONGLONG elapsed = (nowMs >= at.start_ms) ? (nowMs - at.start_ms) : 0;
        ULONGLONG total = at.fadein_ms + at.hold_ms + at.fadeout_ms;
        if (elapsed >= total) {
            state.activeTitles.erase(state.activeTitles.begin() + static_cast<ptrdiff_t>(idx));
            continue;
        }
        idx++;

        float alphaF = 1.0f;
        if (at.fadein_ms > 0 && elapsed < at.fadein_ms) {
            alphaF = static_cast<float>(elapsed) / static_cast<float>(at.fadein_ms);
        } else if (at.fadeout_ms > 0 && elapsed > at.fadein_ms + at.hold_ms) {
            ULONGLONG outEl = elapsed - (at.fadein_ms + at.hold_ms);
            alphaF = 1.0f - static_cast<float>(outEl) / static_cast<float>(at.fadeout_ms);
        }
        int alpha = std::clamp(static_cast<int>(alphaF * 180.0f), 0, 180);
        if (alpha <= 0) continue;

        std::vector<std::wstring> lines;
        for (auto part : std::wstring_view(at.text) | std::views::split(L'\n')) {
            lines.emplace_back(part.begin(), part.end());
        }

        const int safeMargin = std::max(16, std::min(screenW, screenH) / 40);
        int totalH = static_cast<int>(lines.size()) * lineStep;
        int baseY = (at.y < 0.0f)
            ? (screenH - totalH) / 2
            : std::clamp(static_cast<int>(at.y * static_cast<float>(screenH)),
                         safeMargin, std::max(safeMargin, screenH - safeMargin - totalH));

        for (size_t li = 0; li < lines.size(); ++li) {
            if (lines[li].empty()) continue;
            int w = titleAtlas_.MeasureWidth(gl, lines[li]);
            int x = (at.x < 0.0f)
                ? (screenW - w) / 2
                : std::clamp(static_cast<int>(at.x * static_cast<float>(screenW)),
                             safeMargin, std::max(safeMargin, screenW - safeMargin - w));
            int y = baseY + static_cast<int>(li) * lineStep;
            const bool hasCol = (at.r != 0 || at.g != 0 || at.b != 0);
            uint8_t cr = hasCol ? at.r : 255;
            uint8_t cg = hasCol ? at.g : 255;
            uint8_t cb = hasCol ? at.b : 255;
            titleAtlas_.DrawText(gl, x, y, lines[li], cr, cg, cb, static_cast<uint8_t>(alpha), false);
        }
    }
}

void OverlayRenderer::DrawRoundedRect(glfont::GlApi& gl, int x0, int y0, int x1, int y1, int radius,
                                      uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (x1 <= x0 || y1 <= y0 || a == 0) return;
    int rad = std::max(0, std::min({radius, (x1 - x0) / 2, (y1 - y0) / 2}));
    gl.glDisable(glfont::GlApi::kTexture2D);
    gl.glColor4ub(r, g, b, a);
    gl.glBegin(glfont::GlApi::kQuads);
    auto emitQuad = [&](int qx0, int qy0, int qx1, int qy1) {
        if (qx1 <= qx0 || qy1 <= qy0) return;
        gl.glVertex2f(static_cast<float>(qx0), static_cast<float>(qy0));
        gl.glVertex2f(static_cast<float>(qx1), static_cast<float>(qy0));
        gl.glVertex2f(static_cast<float>(qx1), static_cast<float>(qy1));
        gl.glVertex2f(static_cast<float>(qx0), static_cast<float>(qy1));
    };
    if (rad <= 0) {
        emitQuad(x0, y0, x1, y1);
    } else {
        for (int row = 0; row < rad; ++row) {
            double dy = static_cast<double>(rad) - static_cast<double>(row) - 0.5;
            double dx = std::sqrt(std::max(0.0, static_cast<double>(rad * rad) - dy * dy));
            int inset = std::max(0, rad - static_cast<int>(std::lround(dx)));
            emitQuad(x0 + inset, y0 + row, x1 - inset, y0 + row + 1);
            emitQuad(x0 + inset, y1 - row - 1, x1 - inset, y1 - row);
        }
        emitQuad(x0, y0 + rad, x1, y1 - rad);
    }
    gl.glEnd();
    gl.glEnable(glfont::GlApi::kTexture2D);
}

void OverlayRenderer::Render(glfont::GlApi& gl, core::CaptionState& state,
                             int screenW, int screenH, bool showPreview) {
    if (screenW <= 0 || screenH <= 0) return;
    if (!gl.Load()) return;
    HGLRC ctx = gl.wglGetCurrentContext();
    if (!ctx) return;
    gl.ResolveExtensions();

    SrwExclusiveGuard lockGuard(state.lock);
    const ULONGLONG realNow = GetTickCount64();
    const bool hasToast = !state.toastText.empty() && realNow < state.toastUntilRealMs;
    const bool paused = state.IsGamePausedLocked(realNow);
    const bool usePreview = showPreview && (paused || !state.cfg.enable_subtitles || state.captions.empty());
    const bool drawCaptions = (!paused && state.cfg.enable_subtitles && !state.captions.empty()) || usePreview;
    const bool drawTitles = !paused && !state.activeTitles.empty();
    if (!drawCaptions && !drawTitles && !hasToast) {
        return;
    }

    const auto& cfg = state.cfg;
    int tall = (cfg.font_size > 0) ? cfg.font_size : std::max(14, (screenH * 20) / 1080);
    std::wstring face = core::Utf8ToWide(cfg.font_name);
    if (face.empty()) face = L"Tahoma";

    gl.glPushAttrib(glfont::GlApi::kAllAttribBits);
    gl.glPushClientAttrib(glfont::GlApi::kClientAllAttribBits);

    if (auto res = atlas_.EnsureReady(gl, ctx, face, tall, false, false); !res) {
        core::LogMsg("[gl] atlas_ failed: %s", res.error().c_str());
        gl.glPopClientAttrib();
        gl.glPopAttrib();
        return;
    }
    bool voxReady = voxAtlas_.EnsureReady(gl, ctx, L"Tahoma", tall, true, false).has_value();
    bool speakerReady = speakerAtlas_.EnsureReady(gl, ctx, face, tall, false, true).has_value();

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

    int fontH = atlas_.LineHeight();

    if (drawTitles) {
        int titleTall = std::max(16, (screenH * 24) / 1080);
        if (titleAtlas_.EnsureReady(gl, ctx, L"Trebuchet MS", titleTall, false, false).has_value()) {
            DrawActiveTitles(gl, state, screenW, screenH, titleAtlas_.LineHeight());
        }
    }

    if (drawCaptions) {
        std::deque<core::ActiveCaption> previewStorage;
        if (usePreview) {
            const bool ru = cfg.IsUiRussian();
            auto getCol = [&](std::string_view k, subs::Rgb def) {
                auto it = cfg.named_colors.find(k);
                return (it != cfg.named_colors.end()) ? it->second : def;
            };
            core::ActiveCaption c1;
            c1.text = ru
                ? L"[\u0423\u0447\u0451\u043D\u044B\u0439] \u0414\u043E\u0431\u0440\u043E\u0435 \u0443\u0442\u0440\u043E, \u043C\u0438\u0441\u0442\u0435\u0440 \u0424\u0440\u0438\u043C\u0435\u043D. \u041F\u043E\u0445\u043E\u0436\u0435, \u0432\u044B \u0441\u0435\u0433\u043E\u0434\u043D\u044F \u043E\u043F\u043E\u0437\u0434\u0430\u043B\u0438."
                : L"[Scientist] Good morning, Mr. Freeman. Looks like you're running late.";
            c1.color = getCol("color_scientist", {255, 165, 55});
            c1.cat = subs::RoleCat::NPC;
            c1.start_ms = 0;
            c1.expire_ms = state.gameMs + 5000ULL;
            previewStorage.push_back(std::move(c1));
            if (cfg.IsCategoryEnabled(subs::RoleCat::SFX)) {
                core::ActiveCaption c2;
                c2.text = ru ? L"[\u0414\u0432\u0435\u0440\u044C \u043E\u0442\u043A\u0440\u044B\u0432\u0430\u0435\u0442\u0441\u044F]" : L"[Door opens]";
                c2.color = getCol("color_sfx", {185, 195, 205});
                c2.cat = subs::RoleCat::SFX;
                c2.start_ms = 0;
                c2.expire_ms = state.gameMs + 5000ULL;
                previewStorage.push_back(std::move(c2));
            }
        }
        auto& activeCaps = usePreview ? previewStorage : state.captions;
        const bool isHl2Style = (cfg.style == "hl2");
        const int padX = 16, padY = isHl2Style ? 10 : 8;
        const int safeMargin = std::max(16, std::min(screenW, screenH) / 40);
        const int widthPct = (isHl2Style && cfg.max_width_pct == 62) ? 48 : cfg.max_width_pct;
        int maxBoxW = std::min((screenW * widthPct) / 100,
                               std::max(40, screenW - safeMargin * 2));
        int lineStep = fontH + (isHl2Style ? 4 : 3);

        struct RenderLine {
            std::wstring txt;
            subs::Rgb col;
            int w;
            uint8_t alpha;
            glfont::FontAtlas* atlas;
            bool isFirstLine;
            subs::RoleCat cat;
        };
        auto drawLineText = [&](const RenderLine& rl, int x, int y) {
            glfont::FontAtlas& a = *rl.atlas;
            const uint8_t br = isHl2Style ? static_cast<uint8_t>(rl.col.r) : 255;
            const uint8_t bg = isHl2Style ? static_cast<uint8_t>(rl.col.g) : 255;
            const uint8_t bb = isHl2Style ? static_cast<uint8_t>(rl.col.b) : 255;
            if (core::IsSfxCat(rl.cat)) {
                a.DrawText(gl, x, y, rl.txt, static_cast<uint8_t>(rl.col.r), static_cast<uint8_t>(rl.col.g),
                           static_cast<uint8_t>(rl.col.b), rl.alpha);
                return;
            }
            if (!isHl2Style && rl.isFirstLine && !rl.txt.empty() && rl.txt[0] == L'[') {
                size_t rb = rl.txt.find(L']');
                if (rb != std::wstring::npos) {
                    std::wstring speaker = rl.txt.substr(0, rb + 1);
                    std::wstring body = rl.txt.substr(rb + 1);
                    glfont::FontAtlas& spAtlas = speakerReady ? speakerAtlas_ : a;
                    spAtlas.DrawText(gl, x, y, speaker, static_cast<uint8_t>(rl.col.r),
                                     static_cast<uint8_t>(rl.col.g), static_cast<uint8_t>(rl.col.b), rl.alpha);
                    if (!body.empty()) {
                        int spW = spAtlas.MeasureWidth(gl, speaker);
                        a.DrawText(gl, x + spW, y, body, br, bg, bb, rl.alpha);
                    }
                    return;
                }
            }
            a.DrawText(gl, x, y, rl.txt, br, bg, bb, rl.alpha);
        };

        std::vector<std::vector<RenderLine>> perCap;
        perCap.reserve(activeCaps.size());
        int totalLines = 0;
        ULONGLONG hl2CapElapsedMs = 0;
        ULONGLONG hl2CapDurMs = 1;
        for (size_t ci = 0; ci < activeCaps.size(); ++ci) {
            auto& cap = activeCaps[ci];
            float fIn = usePreview ? 1.0f
                : ((state.gameMs >= cap.start_ms)
                    ? std::clamp(static_cast<float>(state.gameMs - cap.start_ms) / 150.0f, 0.0f, 1.0f)
                    : 0.0f);
            float fOut = usePreview ? 1.0f
                : ((cap.expire_ms > state.gameMs)
                    ? std::clamp(static_cast<float>(cap.expire_ms - state.gameMs) / 220.0f, 0.0f, 1.0f)
                    : 0.0f);
            uint8_t capAlpha = static_cast<uint8_t>(std::lround(255.0f * std::min(fIn, fOut)));

            const bool useItalic = voxReady && (cap.cat == subs::RoleCat::VOX || core::IsSfxCat(cap.cat) ||
                                                (isHl2Style && cap.cat == subs::RoleCat::HEV));
            glfont::FontAtlas& capAtlas = useItalic ? voxAtlas_ : atlas_;
            auto measureCap = [&](const std::wstring& s) -> int {
                if (!isHl2Style && !core::IsSfxCat(cap.cat) && !s.empty() && s[0] == L'[') {
                    size_t rb = s.find(L']');
                    if (rb != std::wstring::npos) {
                        glfont::FontAtlas& spAtlas = speakerReady ? speakerAtlas_ : capAtlas;
                        return spAtlas.MeasureWidth(gl, s.substr(0, rb + 1)) +
                               capAtlas.MeasureWidth(gl, s.substr(rb + 1));
                    }
                }
                return capAtlas.MeasureWidth(gl, s);
            };
            std::wstring hl2Full;
            if (isHl2Style) {
                hl2Full = cap.text;
                // In HL2 mode: keep [Intercom]/[Radio] (VOX, italic) and SFX [tags].
                // Strip leading [Speaker] / [HEV] tags so dialogue is distinguished purely by color.
                bool stripTag = (cap.cat == subs::RoleCat::NPC || cap.cat == subs::RoleCat::HEV);
                if (stripTag && !hl2Full.empty() && hl2Full[0] == L'[') {
                    size_t rb = hl2Full.find(L']');
                    if (rb != std::wstring::npos) {
                        size_t bodyStart = rb + 1;
                        while (bodyStart < hl2Full.size() && hl2Full[bodyStart] == L' ') {
                            ++bodyStart;
                        }
                        if (bodyStart < hl2Full.size()) {
                            hl2Full.erase(0, bodyStart);
                        }
                    }
                }
                for (size_t p = 0; (p = hl2Full.find(L"||", p)) != std::wstring::npos;) {
                    hl2Full.replace(p, 2, L"\n");
                }
                if (ci + 1 == activeCaps.size()) {
                    hl2CapDurMs = (cap.expire_ms > cap.start_ms) ? (cap.expire_ms - cap.start_ms) : 1ULL;
                    hl2CapElapsedMs = (state.gameMs >= cap.start_ms) ? (state.gameMs - cap.start_ms) : 0;
                }
            }
            const std::wstring& pageTxt = isHl2Style
                ? hl2Full
                : core::GetActiveCaptionText(cap, measureCap, state.gameMs, maxBoxW - padX * 2, cfg.max_lines_per_caption);
            std::vector<RenderLine> lines;
            auto wrapped = core::WrapTextWith(pageTxt, maxBoxW - padX * 2, measureCap);
            for (size_t wi = 0; wi < wrapped.size(); ++wi) {
                int w = (wi == 0) ? measureCap(wrapped[wi]) : capAtlas.MeasureWidth(gl, wrapped[wi]);
                lines.push_back({std::move(wrapped[wi]), cap.color, w, capAlpha, &capAtlas, wi == 0, cap.cat});
            }
            totalLines += static_cast<int>(lines.size());
            perCap.push_back(std::move(lines));
        }
        const int effMaxLines = isHl2Style ? std::min(cfg.max_lines, 4) : cfg.max_lines;
        while (perCap.size() > 1 && totalLines > effMaxLines) {
            size_t victim = core::SelectEvictionIndex(activeCaps);
            if (victim >= perCap.size()) break;
            totalLines -= static_cast<int>(perCap[victim].size());
            perCap.erase(perCap.begin() + static_cast<ptrdiff_t>(victim));
            activeCaps.erase(activeCaps.begin() + static_cast<ptrdiff_t>(victim));
        }
        const int baseBottomY = screenH - (screenH * cfg.bottom_margin_pct) / 100;
        const uint8_t bgAlpha = static_cast<uint8_t>(std::clamp(cfg.bg_alpha, 0, 255));

        std::vector<RenderLine> allLines;
        uint8_t maxLineAlpha = 0;
        for (auto& capLines : perCap) {
            for (auto& rl : capLines) {
                maxLineAlpha = std::max(maxLineAlpha, rl.alpha);
                allLines.push_back(std::move(rl));
            }
        }

        if (!allLines.empty() && maxLineAlpha > 0) {
            int widest = 0;
            for (const auto& rl : allLines) widest = std::max(widest, rl.w);
            int boxW = isHl2Style
                ? maxBoxW
                : std::min(widest + padX * 2, std::max(40, screenW - safeMargin * 2));
            int visibleLines = isHl2Style
                ? std::min(static_cast<int>(allLines.size()), effMaxLines)
                : static_cast<int>(allLines.size());
            int lineGap = isHl2Style ? 4 : 3;
            int boxH = visibleLines * lineStep + padY * 2 - lineGap;
            int boxX = std::clamp((screenW - boxW) / 2, safeMargin, std::max(safeMargin, screenW - safeMargin - boxW));
            int boxY = std::clamp(baseBottomY - boxH, safeMargin, std::max(safeMargin, screenH - safeMargin - boxH));

            uint8_t baseBgA = (isHl2Style && bgAlpha > 0) ? std::max<uint8_t>(bgAlpha, 155) : bgAlpha;
            uint8_t effBgA = static_cast<uint8_t>((static_cast<int>(baseBgA) * static_cast<int>(maxLineAlpha)) / 255);
            if (effBgA > 0) {
                DrawRoundedRect(gl, boxX, boxY, boxX + boxW, boxY + boxH, cfg.bg_radius,
                                static_cast<uint8_t>(cfg.bg_color.r),
                                static_cast<uint8_t>(cfg.bg_color.g),
                                static_cast<uint8_t>(cfg.bg_color.b), effBgA);
            }

            int extraLines = isHl2Style ? std::max(0, static_cast<int>(allLines.size()) - visibleLines) : 0;
            int maxScrollPx = extraLines * lineStep;
            int scrollPx = 0;
            if (extraLines > 0) {
                double stepMs = static_cast<double>(hl2CapDurMs) / static_cast<double>(extraLines + 1);
                double pos = static_cast<double>(hl2CapElapsedMs) / std::max(1.0, stepMs);
                int curStep = std::min(extraLines, static_cast<int>(std::floor(pos)));
                double stepStartMs = static_cast<double>(curStep) * stepMs;
                double animFrac = (curStep > 0)
                    ? std::clamp((static_cast<double>(hl2CapElapsedMs) - stepStartMs) / 350.0, 0.0, 1.0)
                    : 1.0;
                double ease = 1.0 - (1.0 - animFrac) * (1.0 - animFrac);
                double lineOffset = (curStep > 0) ? (static_cast<double>(curStep - 1) + ease) : 0.0;
                scrollPx = std::clamp(static_cast<int>(std::lround(lineOffset * static_cast<double>(lineStep))), 0, maxScrollPx);
                if (gl.glScissor) {
                    int scX = boxX + padX - 2;
                    int scW = std::max(1, boxW - padX * 2 + 4);
                    int scH = std::max(1, boxH - padY * 2 + 4);
                    int scY = screenH - (boxY + padY - 2 + scH);
                    gl.glScissor(scX, scY, scW, scH);
                    gl.glEnable(glfont::GlApi::kScissorTest);
                }
            }

            int y = boxY + padY - scrollPx;
            for (const auto& rl : allLines) {
                if (rl.alpha > 0 && y + lineStep > boxY + padY - 2 && y < boxY + boxH - padY + 2) {
                    int x = boxX + padX;
                    drawLineText(rl, x, y);
                }
                y += lineStep;
            }
            if (maxScrollPx > 0 && gl.glScissor) {
                gl.glDisable(glfont::GlApi::kScissorTest);
            }
        }
    }

    if (hasToast) {
        ULONGLONG rem = state.toastUntilRealMs - realNow;
        float fade = (rem < 350ULL) ? (static_cast<float>(rem) / 350.0f) : 1.0f;
        uint8_t aText = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(255.0f * fade)), 0, 255));
        uint8_t aBg   = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(240.0f * fade)), 0, 240));
        glfont::FontAtlas& tAtlas = speakerReady ? speakerAtlas_ : atlas_;
        int tw = tAtlas.MeasureWidth(gl, state.toastText);
        int th = tAtlas.LineHeight();
        int padX = 14, padY = 7;
        int bx0 = std::max(12, (screenW - (tw + padX * 2)) / 2);
        int by0 = 18;
        int bx1 = std::min(screenW - 12, bx0 + tw + padX * 2);
        int by1 = by0 + th + padY * 2;
        // Native Half-Life VGUI2 olive-green toast with 1px 3D bevel and gold bar
        DrawRoundedRect(gl, bx0, by0, bx1, by1, 0, 76, 88, 68, aBg);
        DrawRoundedRect(gl, bx0, by0, bx1, by0 + 1, 0, 136, 145, 128, aText);
        DrawRoundedRect(gl, bx0, by0, bx0 + 1, by1, 0, 136, 145, 128, aText);
        DrawRoundedRect(gl, bx0, by1 - 1, bx1, by1, 0, 40, 46, 34, aText);
        DrawRoundedRect(gl, bx1 - 1, by0 + 1, bx1, by1, 0, 40, 46, 34, aText);
        DrawRoundedRect(gl, bx0 + 1, by0 + 1, bx0 + 4, by1 - 1, 0, 196, 181, 80, aText);
        tAtlas.DrawText(gl, bx0 + padX, by0 + padY, state.toastText, 216, 222, 211, aText, false);
    }

    gl.glMatrixMode(glfont::GlApi::kTexture);
    gl.glPopMatrix();
    gl.glMatrixMode(glfont::GlApi::kModelview);
    gl.glPopMatrix();
    gl.glMatrixMode(glfont::GlApi::kProjection);
    gl.glPopMatrix();
    gl.glPopClientAttrib();
    gl.glPopAttrib();
    if (prevProg != 0 && gl.glUseProgram) {
        gl.glUseProgram(static_cast<glfont::GlApi::GLuint>(prevProg));
    }
}

} // namespace render
