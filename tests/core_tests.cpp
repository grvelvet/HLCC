#include <cassert>
#include <cstdio>
#include <filesystem>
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
    cfg.ApplyLanguage("ru");

    subs::Database db;
    db.ReloadAll(root, "valve", cfg);
    assert(!db.subtitles.empty());
    assert(!db.titles.empty());

    cfg.ApplyLanguage("en");
    subs::Database dbEn;
    dbEn.ReloadAll(root, "valve", cfg);
    assert(!dbEn.subtitles.empty());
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

void TestAuditRegressionCases(const std::string& root) {
    // 1. ParseFloat rejects NaN/Inf/trailing garbage; ParseInt rejects trailing garbage
    assert(subs::Config::ParseFloat("NaN", 0.5f) == 0.5f);
    assert(subs::Config::ParseFloat("inf", 0.5f) == 0.5f);
    assert(subs::Config::ParseFloat("1.5abc", 0.5f) == 0.5f);
    assert(subs::Config::ParseInt("10px", 42) == 42);

    // 2. UTF-8 BOM on first INI section does not drop [Filtering]
    const std::string bomIni = root + "\\_test_bom_subtitles.ini";
    {
        std::ofstream out(bomIni, std::ios::binary);
        assert(out.good());
        out << "\xEF\xBB\xBF[Filtering]\nmax_distance = 1234\nmin_volume = NaN\n";
    }
    subs::Config cfgBom;
    assert(cfgBom.LoadIni(bomIni, "valve", "").has_value());
    assert(cfgBom.max_distance > 1233.0f && cfgBom.max_distance < 1235.0f);
    assert(cfgBom.min_volume > 0.09f && cfgBom.min_volume < 0.11f);
    std::remove(bomIni.c_str());

    // 3. Failed LoadIni preserves previously loaded Config
    assert(!cfgBom.LoadIni(root + "\\_nonexistent_hlcc_test.ini", "valve", "").has_value());
    assert(cfgBom.max_distance > 1233.0f && cfgBom.max_distance < 1235.0f);

    // 4. Failed Database::ReloadAll preserves previously loaded subtitles and titles
    subs::Config cfg;
    assert(cfg.LoadIni(root + "\\subtitles.ini", "valve", "").has_value());
    cfg.ApplyLanguage("ru");
    subs::Database db;
    db.ReloadAll(root, "valve", cfg);
    const size_t prevSubs = db.subtitles.size();
    const size_t prevTitles = db.titles.size();
    assert(prevSubs > 0 && prevTitles > 0);
    db.ReloadAll(root + "\\_nonexistent_dir", "valve", cfg);
    assert(db.subtitles.size() == prevSubs);
    assert(db.titles.size() == prevTitles);

    // 5. IsGamePausedLocked handles nowRealMs < lastHudRedrawRealMs without unsigned underflow
    core::CaptionState st;
    st.lastHudRedrawRealMs = 5000;
    st.lastTimeAdvanceRealMs = 5000;
    assert(st.IsGamePausedLocked(4900) == true);
    assert(st.IsGamePausedLocked(5050) == false);

    // 6. WrapTextWith breaks oversized single word and collapses extra spaces
    auto measure10 = [](const std::wstring& s) { return static_cast<int>(s.size()) * 10; };
    auto wrappedLong = core::WrapTextWith(L"ABCDEFGHIJ", 40, measure10);
    assert(wrappedLong.size() == 3);
    assert(wrappedLong[0] == L"ABCD" && wrappedLong[1] == L"EFGH" && wrappedLong[2] == L"IJ");
    auto wrappedSpaces = core::WrapTextWith(L"a  b", 200, measure10);
    assert(wrappedSpaces.size() == 1 && wrappedSpaces[0] == L"a b");

    // 7. SplitSentenceClauses preserves Cyrillic lowercase abbreviations ("д.ф.н.")
    auto cyrClauses = core::SplitSentenceClauses(L"\u0423\u0447\u0451\u043d\u044b\u0439 \u0434.\u0444.\u043d. \u0438\u0432\u0430\u043d\u043e\u0432.");
    assert(cyrClauses.size() == 1);

    // 8. LoadSubtitlesTsv rejects malformed DURATION_MS ("12abc") and defaults to 2000
    const std::string badTsv = root + "\\_test_bad_dur.tsv";
    {
        std::ofstream out(badTsv, std::ios::binary);
        assert(out.good());
        out << "test/bad_dur\t12abc\tHello world\n";
    }
    subs::Database dbBad;
    auto tsvRes = dbBad.LoadSubtitlesTsv(badTsv);
    assert(tsvRes.has_value() && *tsvRes == 1);
    assert(dbBad.subtitles.at("test/bad_dur").duration_ms == 2000);
    std::remove(badTsv.c_str());

    // 9. SfxGroupKey does not match "die" inside "soldier"
    assert(st.SfxGroupKey("hgrunt/soldier_idle1") == "hgrunt/soldier_idle");

    // 10. hlcc/<mod>/ takes priority over legacy <mod>/, with fallback to <mod>/ when hlcc/<mod>/ is absent
    namespace fs = std::filesystem;
    const fs::path tmpRoot = fs::path(root) / "_test_hlcc_layout";
    std::error_code ec;
    fs::remove_all(tmpRoot, ec);
    fs::create_directories(tmpRoot / "hlcc" / "valve");
    fs::create_directories(tmpRoot / "valve");
    fs::create_directories(tmpRoot / "mymod");
    {
        std::ofstream(tmpRoot / "valve" / "subtitles_en.tsv", std::ios::binary)
            << "shared/line\t2000\tLegacy Valve\n";
        std::ofstream(tmpRoot / "hlcc" / "valve" / "subtitles_en.tsv", std::ios::binary)
            << "shared/line\t2000\tHLCC Valve\n";
        std::ofstream(tmpRoot / "mymod" / "subtitles_en.tsv", std::ios::binary)
            << "mod/line\t2000\tLegacy Mod\n";
    }
    subs::Config layoutCfg;
    layoutCfg.ApplyLanguage("en");
    subs::Database layoutDb;
    layoutDb.ReloadAll(tmpRoot.string(), "mymod", layoutCfg);
    std::string normOut;
    const auto* eValve = layoutDb.FindSubtitle("shared/line", normOut);
    const auto* eMod = layoutDb.FindSubtitle("mod/line", normOut);
    assert(eValve != nullptr && eValve->text == "HLCC Valve");
    assert(eMod != nullptr && eMod->text == "Legacy Mod");

    // 11. Third-party mod with liblist.gam fallback_dir + [Mod:mymod] + hlcc/<mod>/ 3-tier inheritance
    fs::create_directories(tmpRoot / "hlcc" / "bshift");
    fs::create_directories(tmpRoot / "hlcc" / "mymod");
    {
        std::ofstream(tmpRoot / "mymod" / "liblist.gam", std::ios::binary)
            << "game \"My Custom Mod\"\nfallback_dir \"bshift\"\n";
        std::ofstream(tmpRoot / "hlcc" / "subtitles.ini", std::ios::binary)
            << "[Filtering]\nlanguage = en\n[Mod:mymod]\nhud_scale = 1.75\n";
        std::ofstream(tmpRoot / "hlcc" / "bshift" / "subtitles_en.tsv", std::ios::binary)
            << "bshift/line\t2000\tBShift Line\n";
        std::ofstream(tmpRoot / "hlcc" / "mymod" / "subtitles_en.tsv", std::ios::binary)
            << "mod/line\t2000\tHLCC Mod Override\n";
    }
    subs::Config thirdCfg;
    std::string thirdFb = subs::Database::ReadLiblistFallbackDir((tmpRoot / "mymod").string());
    assert(thirdFb == "bshift");
    assert(thirdCfg.LoadIni((tmpRoot / "hlcc" / "subtitles.ini").string(), "mymod", thirdFb).has_value());
    assert(thirdCfg.hud_scale > 1.74f && thirdCfg.hud_scale < 1.76f);
    subs::Database thirdDb;
    thirdDb.ReloadAll(tmpRoot.string(), "mymod", thirdCfg);
    assert(thirdDb.FindSubtitle("shared/line", normOut)->text == "HLCC Valve");
    assert(thirdDb.FindSubtitle("bshift/line", normOut)->text == "BShift Line");
    assert(thirdDb.FindSubtitle("mod/line", normOut)->text == "HLCC Mod Override");
    fs::remove_all(tmpRoot, ec);
}

} // namespace

int main(int argc, char** argv) {
    const std::string root = ResolveRootDir(argc, argv);
    TestConfigAndModProfiles(root);
    TestDatabaseAndLayout(root);
    TestAllyEnemyColors(root);
    TestStopFadeCooldownsAndEviction(root);
    TestAuditRegressionCases(root);
    std::printf("ALL HLCC CORE TESTS PASSED\n");
    return 0;
}
