#include <cassert>
#include <cstdio>
#include <fstream>
#include <string>

#include "core/caption_state.hpp"
#include "core/config.hpp"
#include "core/database.hpp"
#include "core/log.hpp"
#include "core/text_layout.hpp"

namespace {

std::string ResolveRootDir(int argc, char** argv) {
    if (argc >= 2 && argv[1] && argv[1][0]) {
        return argv[1];
    }
    if (std::ifstream("subtitles.ini").good()) return ".";
    if (std::ifstream("..\\subtitles.ini").good()) return "..";
    return ".";
}

void TestConfigAndModProfiles(const std::string& root) {
    const std::string iniPath = root + "\\subtitles.ini";

    subs::Config cfgValve;
    assert(cfgValve.LoadIni(iniPath, "valve", "").has_value());
    assert(cfgValve.enable_hev == true);
    assert(cfgValve.restore_unused_hev == true);
    assert(cfgValve.captions_mode == "full");
    assert(cfgValve.use_attenuation_cutoff == true);
    assert(cfgValve.hud_scale >= 0.99f && cfgValve.hud_scale <= 1.01f);

    subs::Config cfgBshift;
    assert(cfgBshift.LoadIni(iniPath, "bshift", "").has_value());
    assert(cfgBshift.enable_hev == false);
    assert(cfgBshift.restore_unused_hev == false);
    assert(cfgBshift.hud_compact_armor == true);
    assert(cfgBshift.hud_scale > 1.4f && cfgBshift.hud_scale < 1.6f);

    subs::Config cfgGearbox;
    assert(cfgGearbox.LoadIni(iniPath, "gearbox", "").has_value());
    assert(cfgGearbox.enable_hev == false);
    assert(cfgGearbox.hud_compact_armor == true);
    assert(cfgGearbox.enable_gl_flashlight == false);

    subs::Config cfgMmod;
    assert(cfgMmod.LoadIni(iniPath, "hl1mmod", "valve").has_value());
    assert(cfgMmod.hud_scale >= 0.99f && cfgMmod.hud_scale <= 1.01f);
    assert(cfgMmod.enable_gl_flashlight == false);

    // captions_mode toggling
    assert(cfgValve.IsCategoryEnabled(subs::RoleCat::SFX));
    assert(cfgValve.ApplySettingKey("captions_mode", "dialogue"));
    assert(cfgValve.captions_mode == "dialogue");
    assert(!cfgValve.IsCategoryEnabled(subs::RoleCat::SFX));
    assert(!cfgValve.IsCategoryEnabled(subs::RoleCat::SFX_DANGER));
    assert(cfgValve.IsCategoryEnabled(subs::RoleCat::NPC));
    assert(cfgValve.IsCategoryEnabled(subs::RoleCat::VOX));
    assert(cfgValve.IsCategoryEnabled(subs::RoleCat::HEV));
}

void TestDatabaseAndLayout(const std::string& root) {
    subs::Config cfg;
    assert(cfg.LoadIni(root + "\\subtitles.ini", "valve", "").has_value());

    subs::Database db;
    db.ReloadAll(root, "valve", cfg);
    assert(!db.subtitles.empty());
    assert(!db.titles.empty());
    assert(subs::Database::NormalizeKey("!SOUND\\Scientist/Test.WAV") == "scientist/test");

    std::string norm;
    const auto* entry = db.FindSubtitle("scientist/headcrab.wav", norm);
    assert(norm == "scientist/headcrab");
    assert(entry != nullptr && !entry->text.empty());

    auto measure = [](const std::wstring& s) { return static_cast<int>(s.size()) * 10; };
    auto pages = core::BuildCaptionPages(
        L"[Barney] First part here.||Second part here.",
        1000, 5000, 2, 400, measure);
    assert(pages.size() == 2);
    assert(pages[0].text == L"[Barney] First part here.");
    assert(pages[1].text == L"[Barney] Second part here.");
    assert(pages[0].end_ms == pages[1].start_ms);
}

void TestAllyEnemyColors(const std::string& root) {
    subs::Config cfg;
    assert(cfg.LoadIni(root + "\\subtitles.ini", "gearbox", "").has_value());
    auto [allyCol, allyCat] = cfg.Classify("fgrunt/fg_hello");
    auto [enemyCol, enemyCat] = cfg.Classify("hgrunt/hg_alert");
    assert(allyCat == subs::RoleCat::NPC && enemyCat == subs::RoleCat::NPC);
    assert(allyCol.r != enemyCol.r || allyCol.g != enemyCol.g || allyCol.b != enemyCol.b);
}

void TestStopFadeCooldownsAndEviction(const std::string& root) {
    core::CaptionState st;
    assert(st.cfg.LoadIni(root + "\\subtitles.ini", "valve", "").has_value());

    // Creature death cooldown splits cleanly from attack/idle cooldown
    assert(st.SfxGroupKey("gonome/gonome_idle1") == "gonome");
    assert(st.SfxGroupKey("gonome/gonome_death2") == "gonome:die");
    assert(st.SfxGroupKey("headcrab/hc_die1") == "headcrab:die");
    assert(st.SfxGroupKey("squeek/sqk_hunt1") == "squeek");

    // SND_STOP smooth fadeOut clamps expire_ms to gameMs + 220 without erasing immediately
    st.gameMs = 5000;
    core::ActiveCaption npcCap;
    npcCap.key = "scientist/longline";
    npcCap.cat = subs::RoleCat::NPC;
    npcCap.entnum = 7;
    npcCap.channel = 2;
    npcCap.expire_ms = 15000;

    core::ActiveCaption hevCap;
    hevCap.key = "fvox/beep";
    hevCap.cat = subs::RoleCat::HEV;
    hevCap.entnum = 7;
    hevCap.channel = 2;
    hevCap.expire_ms = 15000;

    st.captions.push_back(npcCap);
    st.captions.push_back(hevCap);

    size_t faded = st.DropForChannelLocked(7, 2, nullptr, true);
    assert(faded == 1);
    assert(st.captions.size() == 2);
    assert(st.captions[0].expire_ms == 5220);
    assert(st.captions[1].expire_ms == 15000); // HEV preserved

    // Channel replacement (fadeOut = false) erases immediately while preserving HEV
    size_t erased = st.DropForChannelLocked(7, 2, nullptr, false);
    assert(erased == 1);
    assert(st.captions.size() == 1);
    assert(st.captions[0].cat == subs::RoleCat::HEV);

    // Priority eviction removes SFX before VOX/NPC, never touches newest entry
    st.captions.clear();
    core::ActiveCaption cVox;  cVox.cat  = subs::RoleCat::VOX;
    core::ActiveCaption cSfx;  cSfx.cat  = subs::RoleCat::SFX_DANGER;
    core::ActiveCaption cNpc;  cNpc.cat  = subs::RoleCat::NPC;
    core::ActiveCaption cLast; cLast.cat = subs::RoleCat::SFX;
    st.captions.push_back(cVox);
    st.captions.push_back(cSfx);
    st.captions.push_back(cNpc);
    st.captions.push_back(cLast);
    assert(core::SelectEvictionIndex(st.captions) == 1); // SFX_DANGER evicted over VOX & newest SFX
}

} // namespace

int main(int argc, char** argv) {
    const std::string root = ResolveRootDir(argc, argv);
    TestConfigAndModProfiles(root);
    TestDatabaseAndLayout(root);
    TestAllyEnemyColors(root);
    TestStopFadeCooldownsAndEviction(root);
    std::printf("ALL HLCC CORE TESTS PASSED\n");
    return 0;
}
