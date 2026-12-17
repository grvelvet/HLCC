#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "core/caption_state.hpp"
#include "core/config.hpp"
#include "core/database.hpp"
#include "core/input_capture_logic.hpp"
#include "core/log.hpp"
#include "core/text_layout.hpp"

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::filesystem::path d) : dir(std::move(d)) {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        assert(!ec);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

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
    bool okValve = cfgValve.LoadIni(iniPath, "valve", "").has_value();
    assert(okValve);
    assert(cfgValve.enable_hev == true);
    assert(cfgValve.restore_unused_hev == true);
    assert(cfgValve.captions_mode == "full");
    assert(cfgValve.use_attenuation_cutoff == true);
    assert(cfgValve.hud_scale >= 0.99f && cfgValve.hud_scale <= 1.01f);

    subs::Config cfgBshift;
    bool okBshift = cfgBshift.LoadIni(iniPath, "bshift", "").has_value();
    assert(okBshift);
    assert(cfgBshift.enable_hev == false);
    assert(cfgBshift.restore_unused_hev == false);
    assert(cfgBshift.hud_compact_armor == true);
    assert(cfgBshift.hud_scale > 1.4f && cfgBshift.hud_scale < 1.6f);

    subs::Config cfgGearbox;
    bool okGearbox = cfgGearbox.LoadIni(iniPath, "gearbox", "").has_value();
    assert(okGearbox);
    assert(cfgGearbox.enable_hev == false);
    assert(cfgGearbox.hud_compact_armor == true);

    subs::Config cfgMmod;
    bool okMmod = cfgMmod.LoadIni(iniPath, "hl1mmod", "valve").has_value();
    assert(okMmod);
    assert(cfgMmod.hud_scale >= 0.99f && cfgMmod.hud_scale <= 1.01f);
    assert(cfgMmod.restore_unused_hev == false);

    // captions_mode toggling
    assert(cfgValve.IsCategoryEnabled(subs::RoleCat::SFX));
    bool okMode = cfgValve.ApplySettingKey("captions_mode", "dialogue");
    assert(okMode);
    assert(cfgValve.captions_mode == "dialogue");
    assert(!cfgValve.IsCategoryEnabled(subs::RoleCat::SFX));
    assert(!cfgValve.IsCategoryEnabled(subs::RoleCat::SFX_DANGER));
    assert(cfgValve.IsCategoryEnabled(subs::RoleCat::NPC));
    assert(cfgValve.IsCategoryEnabled(subs::RoleCat::VOX));
    assert(cfgValve.IsCategoryEnabled(subs::RoleCat::HEV));
}

void TestDatabaseAndLayout(const std::string& root) {
    subs::Config cfg;
    bool okLoad = cfg.LoadIni(root + "\\subtitles.ini", "valve", "").has_value();
    assert(okLoad);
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
    bool okLoad = cfg.LoadIni(root + "\\subtitles.ini", "gearbox", "").has_value();
    assert(okLoad);
    auto [allyCol, allyCat] = cfg.Classify("fgrunt/fg_hello");
    auto [enemyCol, enemyCat] = cfg.Classify("hgrunt/hg_alert");
    assert(allyCat == subs::RoleCat::NPC && enemyCat == subs::RoleCat::NPC);
    assert(allyCol.r != enemyCol.r || allyCol.g != enemyCol.g || allyCol.b != enemyCol.b);
}

void TestStopFadeCooldownsAndEviction(const std::string& root) {
    core::CaptionState st;
    bool okLoad = st.cfg.LoadIni(root + "\\subtitles.ini", "valve", "").has_value();
    assert(okLoad);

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
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path baseTmp = fs::temp_directory_path(ec);
    if (ec || baseTmp.empty()) baseTmp = fs::path(root);
    TempDirGuard tmpGuard(baseTmp / "hlcc_core_tests_tmp");
    const fs::path& tmpRoot = tmpGuard.dir;

    // 1. ParseFloat rejects NaN/Inf/trailing garbage; ParseInt rejects trailing garbage
    assert(subs::Config::ParseFloat("NaN", 0.5f) == 0.5f);
    assert(subs::Config::ParseFloat("inf", 0.5f) == 0.5f);
    assert(subs::Config::ParseFloat("1.5abc", 0.5f) == 0.5f);
    assert(subs::Config::ParseInt("10px", 42) == 42);

    // 2. UTF-8 BOM on first INI section does not drop [Filtering]
    const std::string bomIni = (tmpRoot / "_test_bom_subtitles.ini").string();
    {
        std::ofstream out(bomIni, std::ios::binary);
        assert(out.good());
        out << "\xEF\xBB\xBF[Filtering]\nmax_distance = 1234\nmin_volume = NaN\n";
    }
    subs::Config cfgBom;
    bool okBom = cfgBom.LoadIni(bomIni, "valve", "").has_value();
    assert(okBom);
    assert(cfgBom.max_distance > 1233.0f && cfgBom.max_distance < 1235.0f);
    assert(cfgBom.min_volume > 0.09f && cfgBom.min_volume < 0.11f);

    // 3. Failed LoadIni preserves previously loaded Config
    bool okMissing = cfgBom.LoadIni((tmpRoot / "_nonexistent_hlcc_test.ini").string(), "valve", "").has_value();
    assert(!okMissing);
    assert(cfgBom.max_distance > 1233.0f && cfgBom.max_distance < 1235.0f);

    // 4. Failed Database::ReloadAll preserves previously loaded subtitles and titles
    subs::Config cfg;
    bool okCfg = cfg.LoadIni(root + "\\subtitles.ini", "valve", "").has_value();
    assert(okCfg);
    cfg.ApplyLanguage("ru");
    subs::Database db;
    db.ReloadAll(root, "valve", cfg);
    const size_t prevSubs = db.subtitles.size();
    const size_t prevTitles = db.titles.size();
    assert(prevSubs > 0 && prevTitles > 0);
    db.ReloadAll((tmpRoot / "_nonexistent_dir").string(), "valve", cfg);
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
    const std::string badTsv = (tmpRoot / "_test_bad_dur.tsv").string();
    {
        std::ofstream out(badTsv, std::ios::binary);
        assert(out.good());
        out << "test/bad_dur\t12abc\tHello world\n";
    }
    subs::Database dbBad;
    auto tsvRes = dbBad.LoadSubtitlesTsv(badTsv);
    assert(tsvRes.has_value() && *tsvRes == 1);
    assert(dbBad.subtitles.at("test/bad_dur").duration_ms == 2000);

    // 9. SfxGroupKey does not match "die" inside "soldier"
    assert(st.SfxGroupKey("hgrunt/soldier_idle1") == "hgrunt/soldier_idle");

    // 10. hlcc/<mod>/ takes priority over legacy <mod>/, with fallback to <mod>/ when hlcc/<mod>/ is absent
    fs::create_directories(tmpRoot / "hlcc" / "valve", ec);
    assert(!ec);
    fs::create_directories(tmpRoot / "valve", ec);
    assert(!ec);
    fs::create_directories(tmpRoot / "mymod", ec);
    assert(!ec);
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
    fs::create_directories(tmpRoot / "hlcc" / "bshift", ec);
    assert(!ec);
    fs::create_directories(tmpRoot / "hlcc" / "mymod", ec);
    assert(!ec);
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
    bool okThird = thirdCfg.LoadIni((tmpRoot / "hlcc" / "subtitles.ini").string(), "mymod", thirdFb).has_value();
    assert(okThird);
    assert(thirdCfg.hud_scale > 1.74f && thirdCfg.hud_scale < 1.76f);
    subs::Database thirdDb;
    thirdDb.ReloadAll(tmpRoot.string(), "mymod", thirdCfg);
    const auto* eThirdShared = thirdDb.FindSubtitle("shared/line", normOut);
    const auto* eThirdBshift = thirdDb.FindSubtitle("bshift/line", normOut);
    const auto* eThirdMod = thirdDb.FindSubtitle("mod/line", normOut);
    assert(eThirdShared != nullptr && eThirdShared->text == "HLCC Valve");
    assert(eThirdBshift != nullptr && eThirdBshift->text == "BShift Line");
    assert(eThirdMod != nullptr && eThirdMod->text == "HLCC Mod Override");

    // 12. UTF-8 non-ASCII path support for Config, Database, and LogMsg
    const fs::path uniDir = tmpRoot / L"\u0442\u0435\u0441\u0442_\u043f\u0443\u0442\u044c";
    fs::create_directories(uniDir / "hlcc" / "valve", ec);
    assert(!ec);
    {
        std::ofstream(uniDir / "hlcc" / "subtitles.ini", std::ios::binary)
            << "[Files]\nlanguage = en\n[Roles]\n= color_sfx, sfx\nscientist/ = color_scientist, npc\n";
        std::ofstream(uniDir / "hlcc" / "valve" / "subtitles_en.tsv", std::ios::binary)
            << "scientist/hi\t2000\t[Scientist] Hello Unicode\n";
    }
    std::string uniUtf8 = core::WideToUtf8(uniDir.wstring());
    subs::Config uniCfg;
    bool okUniIni = uniCfg.LoadIni(uniUtf8 + "\\hlcc\\subtitles.ini", "valve", "").has_value();
    assert(okUniIni);
    // Empty role prefix "= color_sfx, sfx" must be rejected and not hijack Classify
    auto [clsCol, clsCat] = uniCfg.Classify("barney/hello");
    (void)clsCol;
    assert(clsCat == subs::RoleCat::NPC);
    subs::Database uniDb;
    uniDb.ReloadAll(uniUtf8, "valve", uniCfg);
    const auto* eUni = uniDb.FindSubtitle("scientist/hi", normOut);
    assert(eUni != nullptr && eUni->text == "[Scientist] Hello Unicode");

    // 13. ReadLiblistFallbackDir ignores fallback_dir_extra
    fs::create_directories(tmpRoot / "fbtest", ec);
    assert(!ec);
    {
        std::ofstream(tmpRoot / "fbtest" / "liblist.gam", std::ios::binary)
            << "fallback_dir_extra \"wrong\"\nfallback_dir \"right\"\n";
    }
    assert(subs::Database::ReadLiblistFallbackDir((tmpRoot / "fbtest").string()) == "right");

    // 14. BuildCaptionPages: short duration with 5 pages still gives final page > 0 ms, and pages fit maxLines
    auto shortPages = core::BuildCaptionPages(
        L"[Barney] P1||P2||P3||P4||P5", 1000, 2400, 2, 200, measure10);
    assert(shortPages.size() == 5);
    for (const auto& p : shortPages) {
        assert(p.end_ms > p.start_ms);
    }
    auto longPrefixPages = core::BuildCaptionPages(
        L"[Scientist] one two three four five six seven eight nine ten eleven twelve",
        1000, 9000, 2, 180, measure10);
    assert(longPrefixPages.size() >= 2);
    for (const auto& p : longPrefixPages) {
        assert(core::WrapTextWith(p.text, 180, measure10).size() <= 2);
    }

    // 15. ReloadAllFromDisk(false) reloads DB on language change & invalidates caption pages on font change
    core::CaptionState hotSt;
    hotSt.exeDir = uniUtf8;
    hotSt.activeGameDir = "valve";
    hotSt.iniPath = uniUtf8 + "\\hlcc\\subtitles.ini";
    {
        std::ofstream(uniDir / "hlcc" / "valve" / "subtitles_ru.tsv", std::ios::binary)
            << "scientist/hi\t2000\t[Scientist] Privet\n";
    }
    assert(hotSt.ReloadAllFromDisk(true));
    core::ActiveCaption dummyCap;
    dummyCap.pages.push_back({L"cached", 0, 1000});
    dummyCap.cachedWrapW = 300;
    hotSt.captions.push_back(dummyCap);
    {
        std::ofstream(uniDir / "hlcc" / "subtitles.ini", std::ios::binary)
            << "[Files]\nlanguage = ru\n[Visual]\nfont_size = 28\n";
    }
    assert(hotSt.ReloadAllFromDisk(false));
    assert(hotSt.captions[0].pages.empty());
    const auto* eRu = hotSt.db.FindSubtitle("scientist/hi", normOut);
    assert(eRu != nullptr && eRu->text == "[Scientist] Privet");

    // 16. Config::SaveIniInPlace preserves comments, updates [Mod:<gameDir>] overrides in-place,
    //     uncomments modified defaults, and round-trips cleanly via LoadIni.
    fs::path saveIniPath = tmpRoot / "save_test.ini";
    {
        std::ofstream(saveIniPath, std::ios::binary)
            << "; Header comment\r\n"
            << "[Visual]\r\n"
            << "style=default\r\n"
            << "font_size=20\r\n"
            << "; bg_alpha=128\r\n"
            << "; bg_radius=8\r\n"
            << "\r\n"
            << "[HUD]\r\n"
            << "hud_scale=1.0\r\n"
            << "\r\n"
            << "[Files]\r\n"
            << "language=auto\r\n"
            << "\r\n"
            << "[Filtering]\r\n"
            << "captions_mode=full\r\n"
            << "\r\n"
            << "[Mod:bshift]\r\n"
            << "hud_scale=1.5\r\n";
    }
    subs::Config saveCfg;
    assert(saveCfg.LoadIni(saveIniPath.string(), "bshift").has_value());
    assert(std::fabs(saveCfg.hud_scale - 1.5f) < 0.01f);
    saveCfg.style = "hl2";
    saveCfg.bg_alpha = 200;       // differs from default -> uncomments `; bg_alpha=128`
    saveCfg.hud_scale = 1.8f;     // overridden in [Mod:bshift] -> must update [Mod:bshift], not [HUD]
    saveCfg.ui_lang = "en";       // new key -> appended to [Visual]
    saveCfg.ApplyLanguage("ru");  // updates language=ru in [Files]
    assert(saveCfg.SaveIniInPlace(saveIniPath.string(), "bshift").has_value());

    std::string savedRaw;
    {
        std::ifstream in(saveIniPath, std::ios::binary);
        savedRaw.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    assert(savedRaw.contains("; Header comment"));
    assert(savedRaw.contains("style=hl2"));
    assert(savedRaw.contains("bg_alpha=200"));
    assert(savedRaw.contains("; bg_radius=8")); // untouched default comment
    assert(savedRaw.contains("ui_lang=en"));
    assert(savedRaw.contains("language=ru"));

    subs::Config reloadBshift, reloadValve;
    assert(reloadBshift.LoadIni(saveIniPath.string(), "bshift").has_value());
    assert(reloadValve.LoadIni(saveIniPath.string(), "valve").has_value());
    assert(reloadBshift.style == "hl2");
    assert(reloadBshift.bg_alpha == 200);
    assert(reloadBshift.ui_lang == "en");
    assert(reloadBshift.language == "ru");
    assert(std::fabs(reloadBshift.hud_scale - 1.8f) < 0.01f);
    assert(std::fabs(reloadValve.hud_scale - 1.0f) < 0.01f); // global [HUD] untouched!

    // 17. VirtualMouse & CursorModeResolver (F8 overlay input capture logic)
    {
        using namespace core::input_capture;
        VirtualMouse vm;
        vm.SetBounds(800.0f, 600.0f);
        vm.Reset(400.0f, 300.0f);
        vm.AddDelta(500.0f, -400.0f);
        assert(vm.X() == 799.0f && vm.Y() == 0.0f);
        assert(vm.TakeMotion() == 900.0f);
        assert(vm.TakeMotion() == 0.0f);
        vm.AddWheel(2.0f);
        assert(vm.TakeWheel() == 2.0f && vm.TakeWheel() == 0.0f);

        CursorModeResolver res(CursorMode::Auto);
        assert(res.Update(false, true, false, 30.0f) == CursorOwner::System);
        assert(res.Update(false, true, true, 100.0f) == CursorOwner::System); // at screen edge -> no switch
        assert(res.Update(false, true, false, 40.0f) == CursorOwner::Software); // >= 64px off-edge -> Software
        assert(!res.SystemTracks());
        assert(res.Update(true, true, false, 0.0f) == CursorOwner::System); // real cursor moved -> back to System
        assert(res.SystemTracks());
    }

    // 18. CaptionState::PushAudioLogLocked ring cap & newest-first ordering
    {
        core::CaptionState logSt;
        for (int i = 0; i < 225; ++i) {
            logSt.PushAudioLogLocked({
                "raw_" + std::to_string(i), "norm_" + std::to_string(i), "txt",
                core::AudioLogStatus::Matched, subs::RoleCat::NPC, 10.0f, 1.0f, 1.0f, 1000, 0
            });
        }
        assert(logSt.recentAudio.size() == 200);
        assert(logSt.recentAudio.front().normKey == "norm_224");
        assert(logSt.recentAudio.back().normKey == "norm_25");
    }

    // 19. Config::ResetToDefaults restores global and per-mod defaults while preserving custom colors
    {
        subs::Config rc;
        rc.named_colors["color_custom"] = {11, 22, 33};
        rc.style = "hl2";
        rc.font_size = 36;
        rc.bg_alpha = 250;
        rc.enable_subtitles = false;
        rc.hud_scale = 2.2f;
        rc.ResetToDefaults("bshift");
        assert(rc.style == "default");
        assert(rc.font_size == 0);
        assert(rc.bg_alpha == 128);
        assert(rc.enable_subtitles == true);
        assert(rc.enable_hev == false);
        assert(rc.hud_compact_armor == true);
        assert(std::fabs(rc.hud_scale - 1.5f) < 0.01f);
        assert(rc.named_colors.contains("color_custom"));
        assert(rc.named_colors["color_custom"].r == 11);

        rc.ResetToDefaults("valve");
        assert(rc.enable_hev == true);
        assert(rc.hud_compact_armor == false);
        assert(std::fabs(rc.hud_scale - 1.0f) < 0.01f);

        assert(rc.ApplySettingKey("style", "custom"));
        assert(rc.style == "custom");
    }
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
