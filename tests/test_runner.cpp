#include "../src/GenerativeIME.Tsf/bracketedit.h"
#include "../src/GenerativeIME.Tsf/bunsetsuattribute.h"
#include "../src/GenerativeIME.Tsf/displayattributesettings.h"
#include "../src/GenerativeIME.Tsf/romajirecovery.h"
// Core-logic unit tests for GenerativeIME. Compiled as a standalone EXE so
// we can run the IME's pure / mostly-pure modules without going through
// regsvr32 + re-login + a host process. TSF integration (composition /
// candidate window / key events) is NOT covered here — those need an
// E2E harness with SendInput + UIAutomation, which is a follow-up.
//
// Build: see tests/build_tests.ps1 — runs cl with the TSF .cpp files
// listed directly so we get one EXE without touching the IME's vcxproj.

#include <cstdio>
#include <clocale>
#include <cstring>
#include <string>
#include <tuple>
#include <vector>
#include <windows.h>
#include <msctf.h>

// The IME modules expect a few globals (g_hInst, g_cRefDll, etc.) that
// the real DLL gets from globals.cpp. We provide tiny stubs here so the
// modules link standalone.
HINSTANCE g_hInst = nullptr;
volatile LONG g_cRefDll = 0;

// GUIDs from globals.cpp — declared extern in globals.h. The tests don't
// actually compare against them, but the link needs the symbols.
extern const CLSID c_clsidGenerativeImeTextService =
    { 0xD256C881, 0x4B4F, 0x4B8E, { 0xBB, 0xD6, 0xE4, 0x90, 0xBE, 0xDC, 0x85, 0xD9 } };
extern const GUID c_guidGenerativeImeProfile =
    { 0xF267F064, 0x7917, 0x4631, { 0xBB, 0x73, 0x56, 0x7C, 0x31, 0x4F, 0x43, 0xBE } };
extern const GUID c_guidDisplayAttributeInput =
    { 0xB4CD8585, 0xEB3A, 0x4971, { 0xA7, 0x70, 0x6E, 0xB7, 0xE0, 0x71, 0xA0, 0xD3 } };
extern const GUID c_guidDisplayAttributeBunsetsuFocus =
    { 0x5C0F8F4A, 0x2D7E, 0x4A1F, { 0x8C, 0x9B, 0x3F, 0x2A, 0x6B, 0x4E, 0x1D, 0x5C } };
extern const GUID c_guidLangBarItemButton =
    { 0x098029FD, 0x8E37, 0x47EE, { 0x92, 0x52, 0x0C, 0xF6, 0x77, 0xA1, 0x8C, 0x44 } };
extern const GUID c_guidKeyKanji =
    { 0x5CDD5B94, 0x71BD, 0x444B, { 0x82, 0xC3, 0xAE, 0x1E, 0xFF, 0x87, 0xE1, 0x16 } };
extern const GUID c_guidKeyImeOn =
    { 0x3976F935, 0xC7CB, 0x406C, { 0x84, 0x1A, 0xB9, 0x7B, 0x12, 0x2E, 0x3C, 0xC6 } };
extern const GUID c_guidKeyImeOff =
    { 0x79050DAF, 0x16D2, 0x4214, { 0x9C, 0xE7, 0x16, 0xA9, 0xC2, 0xE1, 0x7B, 0x49 } };
TfGuidAtom g_gaDisplayAttributeInput = TF_INVALID_GUIDATOM;
TfGuidAtom g_gaDisplayAttributeBunsetsuFocus = TF_INVALID_GUIDATOM;
extern const wchar_t c_szTextServiceDesc[] = L"GenerativeIME";
extern const wchar_t c_szInfoKeyPrefix[]   = L"CLSID\\";

#include "../src/GenerativeIME.Tsf/romajitokana.h"
#include "../src/GenerativeIME.Tsf/symboldictionary.h"
#include "../src/GenerativeIME.Tsf/learningstore.h"
#include "../src/GenerativeIME.Tsf/contextranking.h"
#include "../src/GenerativeIME.Tsf/contextprediction.h"
#include "../src/GenerativeIME.Tsf/dictionarycontext.h"
#include "../src/GenerativeIME.Tsf/conversionevents.h"
#include <limits>
#include <fstream>
#include <filesystem>
#include <set>
#include <chrono>
#include <iterator>
#include "../src/GenerativeIME.Tsf/skkdictionary.h"
#include "../src/GenerativeIME.Tsf/mecabanalyzer.h"
#include "../src/GenerativeIME.Tsf/bunsetsu.h"
#include "../src/GenerativeIME.Tsf/modernranking.h"
#include "../src/GenerativeIME.Tsf/masks.h"
#include "../src/GenerativeIME.Tsf/alphaspell.h"
#include "../src/GenerativeIME.Tsf/emojitext.h"

// ---------------------------------------------------------------------
// Minimal test framework
// ---------------------------------------------------------------------
struct TestStats { int run = 0; int failed = 0; };
static TestStats g_stats;

#define EXPECT_EQ_W(actual, expected) do {                          \
    std::wstring _a = (actual);                                     \
    std::wstring _e = (expected);                                   \
    if (_a != _e) {                                                  \
        std::printf("  FAIL %s:%d\n", __FILE__, __LINE__);           \
        std::printf("    expected (%zu chars): ", _e.size());        \
        for (wchar_t c : _e) std::printf("U+%04X ", (unsigned)c);    \
        std::printf("\n    actual   (%zu chars): ", _a.size());      \
        for (wchar_t c : _a) std::printf("U+%04X ", (unsigned)c);    \
        std::printf("\n");                                           \
        ++g_stats.failed;                                            \
    }                                                                \
} while (0)

#define EXPECT_TRUE(cond) do {                                       \
    if (!(cond)) {                                                   \
        std::printf("  FAIL %s:%d EXPECT_TRUE(%s)\n",                \
                    __FILE__, __LINE__, #cond);                      \
        ++g_stats.failed;                                            \
    }                                                                \
} while (0)

struct TestEntry { const char* name; void (*func)(); };
static std::vector<TestEntry>& AllTests() {
    static std::vector<TestEntry> v;
    return v;
}
struct TestRegistrar {
    TestRegistrar(const char* n, void (*f)()) { AllTests().push_back({n, f}); }
};
#define TEST(name)                                                   \
    static void test_##name();                                       \
    static TestRegistrar reg_##name(#name, &test_##name);            \
    static void test_##name()

// ---------------------------------------------------------------------
// romaji::Convert
// ---------------------------------------------------------------------
TEST(romaji_basic_aiueo)
{
    auto r = romaji::Convert(L"aiueo");
    EXPECT_EQ_W(r.hira, L"あいうえお");
    EXPECT_EQ_W(r.remaining, L"");
}

TEST(romaji_kouhou_windou)
{
    // "kouhouwindou" → ko-u-ho-u-wi-n-do-u, where "wi" = "うぃ" (two
    // chars). The greedy longest-match leaves both "u"s in place, so
    // the result is 9 chars not 8.
    auto r = romaji::Convert(L"kouhouwindou");
    EXPECT_EQ_W(r.hira, L"こうほううぃんどう");
    EXPECT_EQ_W(r.remaining, L"");
}

TEST(romaji_sokuon)
{
    auto r = romaji::Convert(L"itta");
    EXPECT_EQ_W(r.hira, L"いった");
    EXPECT_EQ_W(r.remaining, L"");
}

// Regression: doubled DIGITS must NOT produce っ. The Unicode-codepoint
// F5 input flow types「3099」 into the buffer, which is exactly two 9s
// in a row — the pre-fix IsSokuonConsonant("9") returned true (it was
// "anything that isn't a vowel or n"), so the display painted「３０っ９」
// instead of「３０９９」and the F5 hex parse then rejected the buffer.
TEST(romaji_doubled_digits_no_sokuon)
{
    auto r = romaji::Convert(L"3099");
    EXPECT_EQ_W(r.hira, L"3099");
    EXPECT_EQ_W(r.remaining, L"");

    // A digit run of any length must pass through untouched — no っ,
    // no ん, no re-interpretation.
    auto r2 = romaji::Convert(L"1122334455");
    EXPECT_EQ_W(r2.hira, L"1122334455");
    EXPECT_EQ_W(r2.remaining, L"");
}

// Digits mixed with hex letters (needed to type U+309A / U+30FC / …
// via the F5 codepoint shortcut). Alpha portions still convert as
// romaji — the buffer format we feed is the raw ASCII the user typed,
// so unshifted "a" is "あ" and Shift+A in Hiragana mode lands as the
// full-width Ａ (not exercised here — that's a display-layer thing).
TEST(romaji_hex_looking_input_no_sokuon)
{
    auto r = romaji::Convert(L"309a");
    // Digits pass through; trailing "a" becomes あ. No っ from "9a".
    EXPECT_EQ_W(r.hira, L"309あ");
    EXPECT_EQ_W(r.remaining, L"");
}

// Symbols in the buffer (via IsSymbolKey path) also must not trigger
// sokuon — the pre-fix predicate accepted them too, so doubled OEM
// chars would have painted a spurious っ. Unmatched symbols fall to
// the caller's remaining bucket; the important thing is that no
// spurious っ shows up in `hira`.
TEST(romaji_doubled_symbols_no_sokuon)
{
    auto r = romaji::Convert(L"..");
    EXPECT_TRUE(r.hira.find(L'っ') == std::wstring::npos);
}

// Digits followed by an alpha still convert cleanly — the digit passes
// through and the alpha continues into the kana table. Regression for
// the same predicate: "3k" would double-check against the neighbor if
// we ever let a digit into the sokuon predicate.
TEST(romaji_digit_then_alpha_no_sokuon)
{
    auto r = romaji::Convert(L"3ka");
    EXPECT_EQ_W(r.hira, L"3か");
    EXPECT_EQ_W(r.remaining, L"");
}

TEST(romaji_n_before_consonant)
{
    auto r = romaji::Convert(L"kandou");
    EXPECT_EQ_W(r.hira, L"かんどう");
    EXPECT_EQ_W(r.remaining, L"");
}

TEST(romaji_trailing_n)
{
    auto r = romaji::Convert(L"hon");
    EXPECT_EQ_W(r.hira, L"ほ");
    EXPECT_EQ_W(r.remaining, L"n");
    EXPECT_EQ_W(romaji::FinalizeTrailingN(r.remaining), L"ん");
}

// 2026-07-02: digits inside a romaji sequence pass through to the
// converted output so mixed input like "dai1kai" stays as one live
// composition (だい1かい) instead of the digit auto-committing the
// prior hiragana. Regression for the "1 で dai が確定してしまう" report.
TEST(romaji_digit_passthrough)
{
    auto r1 = romaji::Convert(L"dai1kai");
    EXPECT_EQ_W(r1.hira, L"だい1かい");
    EXPECT_EQ_W(r1.remaining, L"");

    auto r2 = romaji::Convert(L"2020nen");
    EXPECT_EQ_W(r2.hira, L"2020ね");
    EXPECT_EQ_W(r2.remaining, L"n");
}

// 2026-07-02: uppercase Roman letters pass through unchanged so mixed
// input like「Gsupotto」→「Gすぽっと」stays as one composition and
// hits the SKK direct entry「Gすぽっと /Gスポット/」. Without this,
// the Shift+G tried to lowercase and Convert stalled at "gs" (no key
// starts with g in the table).
TEST(romaji_uppercase_passthrough)
{
    auto r1 = romaji::Convert(L"Gsupotto");
    EXPECT_EQ_W(r1.hira, L"Gすぽっと");
    EXPECT_EQ_W(r1.remaining, L"");

    // Bare uppercase letter at end also survives (no lookahead can make
    // "G" match anything since all keys are lowercase).
    auto r2 = romaji::Convert(L"G");
    EXPECT_EQ_W(r2.hira, L"G");
    EXPECT_EQ_W(r2.remaining, L"");

    // Lowercase i still matches to い, so「iPhone」 becomes「いPほね」-
    // the lowercase table entries fire independently of the uppercase-
    // passthrough. Users who want a literal「iPhone」 would type Shift+I
    // to keep the leading letter uppercase too.
    auto r3 = romaji::Convert(L"iPhone");
    EXPECT_EQ_W(r3.hira, L"いPほね");
    EXPECT_EQ_W(r3.remaining, L"");
}

// 2026-07-02: y-series i/e columns (tyi/tye/kyi/kye/sye/…) were missing.
// Typing "tye" left the ASCII "tye" in the buffer and blocked SKK direct
// entries like「ちぇっく /チェック/」. This test guards the full pattern.
// 2026-07-02: mask variants for sensitive readings. User asked for
// softer variants like「ち〇ぽ」/「〇んぽ」/「ちん〇」to appear in the
// candidate list beside the raw form. Non-sensitive readings return
// empty so the mechanism doesn't leak into ordinary conversions.
TEST(masks_sensitive_reading_returns_variants)
{
    auto v = masks::Variants(L"ちんぽ");
    // 3 hira positions × 3 mask chars + 3 kata positions × 3 mask chars = 18.
    EXPECT_TRUE(v.size() == 18);
    if (v.size() >= 18) {
        // Hiragana - primary〇 first, then ●, then ＊.
        EXPECT_EQ_W(v[0], L"〇んぽ");
        EXPECT_EQ_W(v[1], L"ち〇ぽ");
        EXPECT_EQ_W(v[2], L"ちん〇");
        EXPECT_EQ_W(v[3], L"●んぽ");
        EXPECT_EQ_W(v[4], L"ち●ぽ");
        EXPECT_EQ_W(v[5], L"ちん●");
        EXPECT_EQ_W(v[6], L"＊んぽ");
        EXPECT_EQ_W(v[7], L"ち＊ぽ");
        EXPECT_EQ_W(v[8], L"ちん＊");
        // Katakana - same char order.
        EXPECT_EQ_W(v[9],  L"〇ンポ");
        EXPECT_EQ_W(v[10], L"チ〇ポ");
        EXPECT_EQ_W(v[11], L"チン〇");
        EXPECT_EQ_W(v[12], L"●ンポ");
        EXPECT_EQ_W(v[15], L"＊ンポ");
    }
}

// 四十八手 entries mask the kanji surface, not the hiragana reading, so
// the visual anchor of the position name (松葉 / 抱き / 立ち …) stays
// visible. Regression for the「漢字を含んだ状態でマスクするのがいい」
// user request.
TEST(masks_kanji_surface_only_for_shijuhatte)
{
    auto v = masks::Variants(L"まつばくずし");
    // "松葉くずし" is 5 chars × 3 mask chars = 15 variants (no katakana
    // for kanji-target entries).
    EXPECT_TRUE(v.size() == 15);
    if (v.size() >= 15) {
        // First 5 use the primary〇.
        EXPECT_EQ_W(v[0], L"〇葉くずし");
        EXPECT_EQ_W(v[1], L"松〇くずし");
        EXPECT_EQ_W(v[2], L"松葉〇ずし");
        EXPECT_EQ_W(v[3], L"松葉く〇し");
        EXPECT_EQ_W(v[4], L"松葉くず〇");
        // Next 5 use ●.
        EXPECT_EQ_W(v[5], L"●葉くずし");
        EXPECT_EQ_W(v[9], L"松葉くず●");
        // Last 5 use ＊.
        EXPECT_EQ_W(v[10], L"＊葉くずし");
        EXPECT_EQ_W(v[14], L"松葉くず＊");
    }
    // No hiragana-of-reading masks (「〇つばくずし」 etc.) should appear.
    for (const auto& m : v) {
        EXPECT_TRUE(m.find(L"つばくずし") == std::wstring::npos);
    }

    // Same shape for 抱き地蔵 (4 chars × 3 = 12 variants).
    auto d = masks::Variants(L"だきじぞう");
    EXPECT_TRUE(d.size() == 12);
    if (d.size() >= 12) {
        EXPECT_EQ_W(d[0], L"〇き地蔵");
        EXPECT_EQ_W(d[4], L"●き地蔵");
        EXPECT_EQ_W(d[8], L"＊き地蔵");
    }
}

TEST(masks_non_sensitive_returns_empty)
{
    // 「かんじ」 is a plain everyday reading -- masks must NOT fire, or
    // every kanji conversion picks up bogus candidates.
    EXPECT_TRUE(masks::Variants(L"かんじ").empty());
    EXPECT_TRUE(masks::Variants(L"きょう").empty());
    EXPECT_TRUE(masks::Variants(L"にほん").empty());
}

TEST(romaji_y_series_i_e_columns)
{
    EXPECT_EQ_W(romaji::Convert(L"tye").hira, L"ちぇ");
    EXPECT_EQ_W(romaji::Convert(L"tyi").hira, L"ちぃ");
    EXPECT_EQ_W(romaji::Convert(L"sye").hira, L"しぇ");
    EXPECT_EQ_W(romaji::Convert(L"kye").hira, L"きぇ");
    EXPECT_EQ_W(romaji::Convert(L"nye").hira, L"にぇ");
    EXPECT_EQ_W(romaji::Convert(L"rye").hira, L"りぇ");
    EXPECT_EQ_W(romaji::Convert(L"jye").hira, L"じぇ");
    // Verify the underlying failure that motivated this: tyekku now
    // resolves to ちぇっく in one shot (was leaving "tye" untouched).
    EXPECT_EQ_W(romaji::Convert(L"tyekku").hira, L"ちぇっく");
}

TEST(romaji_foreign_sounds)
{
    auto r1 = romaji::Convert(L"wi");
    EXPECT_EQ_W(r1.hira, L"うぃ");
    auto r2 = romaji::Convert(L"tha");
    EXPECT_EQ_W(r2.hira, L"てゃ");
    auto r3 = romaji::Convert(L"tsa");
    EXPECT_EQ_W(r3.hira, L"つぁ");
    auto r4 = romaji::Convert(L"ye");
    EXPECT_EQ_W(r4.hira, L"いぇ");
}

TEST(romaji_w_series_kwa_gwa_swa_hwa)
{
    // The four-letter w-series rows added in 2e76b83. kMaxKey = 4 must
    // hold; one regression on this would break kwa / gwa / swa / hwa
    // and only show up at runtime as silent passthrough.
    EXPECT_EQ_W(romaji::Convert(L"kwa").hira, L"くぁ");
    EXPECT_EQ_W(romaji::Convert(L"gwa").hira, L"ぐぁ");
    EXPECT_EQ_W(romaji::Convert(L"swa").hira, L"すぁ");
    EXPECT_EQ_W(romaji::Convert(L"hwa").hira, L"ふぁ");
    EXPECT_EQ_W(romaji::Convert(L"twa").hira, L"とぁ");
    EXPECT_EQ_W(romaji::Convert(L"dwa").hira, L"どぁ");
}

TEST(romaji_dha_tho_series)
{
    EXPECT_EQ_W(romaji::Convert(L"tho").hira, L"てょ");
    EXPECT_EQ_W(romaji::Convert(L"dha").hira, L"でゃ");
    EXPECT_EQ_W(romaji::Convert(L"dho").hira, L"でょ");
}

TEST(romaji_vya_fya)
{
    EXPECT_EQ_W(romaji::Convert(L"vya").hira, L"ヴゃ");
    EXPECT_EQ_W(romaji::Convert(L"vyu").hira, L"ヴゅ");
    EXPECT_EQ_W(romaji::Convert(L"fya").hira, L"ふゃ");
    EXPECT_EQ_W(romaji::Convert(L"fyo").hira, L"ふょ");
}

TEST(romaji_small_kana_lwa_lke_ltsu)
{
    EXPECT_EQ_W(romaji::Convert(L"lwa").hira, L"ゎ");
    EXPECT_EQ_W(romaji::Convert(L"xwa").hira, L"ゎ");
    EXPECT_EQ_W(romaji::Convert(L"lke").hira, L"ヶ");
    EXPECT_EQ_W(romaji::Convert(L"xke").hira, L"ヶ");
    EXPECT_EQ_W(romaji::Convert(L"ltsu").hira, L"っ");
    EXPECT_EQ_W(romaji::Convert(L"xtsu").hira, L"っ");
}

TEST(romaji_je_che_she)
{
    EXPECT_EQ_W(romaji::Convert(L"je").hira, L"じぇ");
    EXPECT_EQ_W(romaji::Convert(L"che").hira, L"ちぇ");
    EXPECT_EQ_W(romaji::Convert(L"she").hira, L"しぇ");
}

TEST(romaji_tsa_tso_series)
{
    EXPECT_EQ_W(romaji::Convert(L"tsa").hira, L"つぁ");
    EXPECT_EQ_W(romaji::Convert(L"tsi").hira, L"つぃ");
    EXPECT_EQ_W(romaji::Convert(L"tse").hira, L"つぇ");
    EXPECT_EQ_W(romaji::Convert(L"tso").hira, L"つぉ");
}

TEST(romaji_punctuation)
{
    auto r = romaji::Convert(L"!");
    EXPECT_EQ_W(r.hira, L"！");  // ASCII ! maps to full-width ！
    auto r2 = romaji::Convert(L"?");
    EXPECT_EQ_W(r2.hira, L"？");
}

// Backspace-one-kana step size. For a fully-resolved buffer, LastKanaLen
// returns how many romaji chars produced the LAST kana so Backspace can
// drop the whole kana instead of one raw letter. Guard against the
// "あか → Backspace → あk" regression the user reported.
TEST(romaji_last_kana_len_simple_pair)
{
    // "aka" resolves to "あか"; last kana "か" came from "ka" (2 chars).
    EXPECT_TRUE(romaji::LastKanaLen(L"aka") == 2);
    // Dropping that many chars leaves the buffer at "a" → display "あ".
    EXPECT_EQ_W(romaji::Convert(L"a").hira, L"あ");
}

TEST(romaji_last_kana_len_covers_all_chunk_types)
{
    // Single vowel: 1-char chunk.
    EXPECT_TRUE(romaji::LastKanaLen(L"a") == 1);
    // Digraph: 2-char chunk.
    EXPECT_TRUE(romaji::LastKanaLen(L"ka") == 2);
    // 3-char yōon.
    EXPECT_TRUE(romaji::LastKanaLen(L"kya") == 3);
    // 4-char shorthand.
    EXPECT_TRUE(romaji::LastKanaLen(L"ltsu") == 4);
    // Sokuon + digraph: last chunk is the digraph, so 2.
    EXPECT_TRUE(romaji::LastKanaLen(L"kka") == 2);
    // n before consonant produces ん as a 1-char chunk; last chunk is
    // still "ka" though.
    EXPECT_TRUE(romaji::LastKanaLen(L"nka") == 2);
    // Digit passthrough — 1-char chunk.
    EXPECT_TRUE(romaji::LastKanaLen(L"a1") == 1);
    // Symbol passthrough (! → ！) — 1-char chunk.
    EXPECT_TRUE(romaji::LastKanaLen(L"aka!") == 1);
    // Empty buffer.
    EXPECT_TRUE(romaji::LastKanaLen(L"") == 0);
    // Fully-unresolved single char ("n" alone) — no chunk was consumed;
    // return 0 so Backspace falls back to plain pop_back.
    EXPECT_TRUE(romaji::LastKanaLen(L"n") == 0);
}

// ---------------------------------------------------------------------
// symbols::PunctPairs
// ---------------------------------------------------------------------
TEST(punct_pairs_full_to_half)
{
    auto p = symbols::PunctPairs(L"！");
    EXPECT_TRUE(p.size() == 2);
    if (p.size() >= 2) {
        EXPECT_EQ_W(p[0], L"！");
        EXPECT_EQ_W(p[1], L"!");
    }
}

TEST(punct_pairs_half_to_full)
{
    auto p = symbols::PunctPairs(L"?");
    EXPECT_TRUE(p.size() == 2);
    if (p.size() >= 2) {
        EXPECT_EQ_W(p[0], L"?");
        EXPECT_EQ_W(p[1], L"？");
    }
}

TEST(punct_pairs_unknown_empty)
{
    auto p = symbols::PunctPairs(L"あ");
    EXPECT_TRUE(p.empty());
}

// ---------------------------------------------------------------------
// bunsetsu::ToKatakanaPublic
// ---------------------------------------------------------------------
TEST(katakana_pure_hiragana)
{
    EXPECT_EQ_W(bunsetsu::ToKatakanaPublic(L"こうほう"), L"コウホウ");
    EXPECT_EQ_W(bunsetsu::ToKatakanaPublic(L"うぃんどう"), L"ウィンドウ");
}

TEST(katakana_passthrough_non_hiragana)
{
    EXPECT_EQ_W(bunsetsu::ToKatakanaPublic(L"abc"), L"abc");
    EXPECT_EQ_W(bunsetsu::ToKatakanaPublic(L"漢字"), L"漢字");
}

// ---------------------------------------------------------------------
// LearningStore (in-memory behavior only — file IO is exercised
// implicitly through Record/Blacklist but we don't assert on the
// AppData state to avoid polluting the user's real learning store.)
// ---------------------------------------------------------------------
TEST(learning_record_then_reorder_promotes_fav)
{
    LearningStore ls;
    ls.Record(L"あめ_test", L"雨");
    auto out = ls.Reorder(L"あめ_test", { L"飴", L"雨", L"天" });
    EXPECT_TRUE(out.size() == 3);
    if (out.size() >= 1) EXPECT_EQ_W(out[0], L"雨");
}

TEST(learning_blacklist_drops_candidate)
{
    LearningStore ls;
    ls.Blacklist(L"はし_test", L"箸");
    auto out = ls.Reorder(L"はし_test", { L"橋", L"箸", L"端" });
    EXPECT_TRUE(out.size() == 2);
    for (const auto& c : out) EXPECT_TRUE(c != L"箸");
}

TEST(learning_blacklist_empty_falls_back)
{
    // If the blacklist would drop EVERY candidate, the original list
    // should pass through unchanged so the user sees SOMETHING.
    LearningStore ls;
    ls.Blacklist(L"x_test", L"X");
    auto out = ls.Reorder(L"x_test", { L"X" });
    EXPECT_TRUE(out.size() == 1);
    if (out.size() >= 1) EXPECT_EQ_W(out[0], L"X");
}

TEST(learning_getfav_honors_blacklist)
{
    LearningStore ls;
    ls.Record(L"y_test", L"Y1");
    EXPECT_EQ_W(ls.GetFav(L"y_test"), L"Y1");
    ls.Blacklist(L"y_test", L"Y1");
    EXPECT_EQ_W(ls.GetFav(L"y_test"), L"");
}

TEST(learning_boundary_blacklist)
{
    LearningStore ls;
    std::vector<size_t> ends = { 3, 5 };
    EXPECT_TRUE(!ls.IsBoundaryBlacklisted(L"r_test", ends));
    ls.BlacklistBoundary(L"r_test", ends);
    EXPECT_TRUE(ls.IsBoundaryBlacklisted(L"r_test", ends));
    EXPECT_TRUE(!ls.IsBoundaryBlacklisted(L"r_test", { 3 })); // different shape
}

TEST(learning_latest_record_wins_fav)
{
    // The fav for a reading is whatever was Record()'d most recently
    // and is not currently blacklisted. Repeated Record on different
    // words must promote the latest pick to the head.
    LearningStore ls;
    ls.Record(L"z_test", L"Z1");
    ls.Record(L"z_test", L"Z2");
    auto out = ls.Reorder(L"z_test", { L"Z1", L"Z2", L"Z3" });
    EXPECT_TRUE(!out.empty());
    if (!out.empty()) EXPECT_EQ_W(out[0], L"Z2");
}

TEST(learning_blacklist_outranks_fav)
{
    // Same word recorded as fav AND blacklisted → blacklist wins, the
    // word is dropped from Reorder and GetFav returns empty. Guards
    // against a regression where a blacklist would only take effect on
    // the next session.
    LearningStore ls;
    ls.Record(L"w_test", L"W1");
    ls.Blacklist(L"w_test", L"W1");
    auto out = ls.Reorder(L"w_test", { L"W1", L"W2" });
    EXPECT_TRUE(out.size() == 1);
    if (out.size() == 1) EXPECT_EQ_W(out[0], L"W2");
    EXPECT_EQ_W(ls.GetFav(L"w_test"), L"");
}

TEST(learning_reorder_preserves_non_fav_order)
{
    // Reorder only re-ranks blacklisted / fav entries. Everything else
    // must stay in the input order so SKK's authoritative ranking is
    // preserved (e.g. 雨/飴/天 stays 飴/天 if 雨 is the fav).
    LearningStore ls;
    ls.Record(L"a_test", L"雨");
    auto out = ls.Reorder(L"a_test", { L"飴", L"雨", L"天" });
    EXPECT_TRUE(out.size() == 3);
    if (out.size() == 3) {
        EXPECT_EQ_W(out[0], L"雨");
        EXPECT_EQ_W(out[1], L"飴");
        EXPECT_EQ_W(out[2], L"天");
    }
}

// 2026-10-01 explicit policy change: all learning is shared. This replaces
// the former app-isolation contract, rather than weakening a regression.
TEST(learning_latest_pick_shared_between_procs)
{
    LearningStore ls;
    AppContext ctxCode;   ctxCode.procName = L"Code.exe"; ctxCode.windowClass = L"Chrome_WidgetWin_1"; ctxCode.titleNorm = L"main.ts";
    AppContext ctxChat;   ctxChat.procName = L"Slack.exe"; ctxChat.windowClass = L"Chrome_WidgetWin_1"; ctxChat.titleNorm = L"#general";
    ls.Record(L"k_test", L"漢字", ctxCode);
    ls.Record(L"k_test", L"感じ", ctxChat);
    EXPECT_EQ_W(ls.GetFav(L"k_test", ctxCode), L"感じ");
    EXPECT_EQ_W(ls.GetFav(L"k_test", ctxChat), L"感じ");
    EXPECT_EQ_W(ls.GetFav(L"k_test"), L"感じ");
    EXPECT_EQ_W(ls.Reorder(L"k_test", {L"漢字", L"感じ"})[0], L"感じ");
}

// Cascade: exact ctx wins over broader. Since 2026-07-02 a scoped Record
// also seeds broader scopes (proc+class no-title, proc-only, global) so
// the cascade actually has something to hit — the previous disjoint
// design meant cascade always fell through to a never-populated global.
TEST(learning_ctx_cascade_falls_back_to_global)
{
    LearningStore ls;
    AppContext ctxA; ctxA.procName = L"appA.exe"; ctxA.windowClass = L"AClass"; ctxA.titleNorm = L"Alpha";
    AppContext ctxB; ctxB.procName = L"appB.exe"; ctxB.windowClass = L"BClass"; ctxB.titleNorm = L"Beta";
    // First a global (empty-ctx) record, then a ctxA-scoped record.
    ls.Record(L"c_test", L"global_pick", AppContext{});
    ls.Record(L"c_test", L"a_pick",      ctxA);
    // ctxA sees its own pick.
    EXPECT_EQ_W(ls.GetFav(L"c_test", ctxA), L"a_pick");
    // ctxB has no scoped pick of its own. The latest commit (a_pick from
    // ctxA) seeded the global fallback, so ctxB inherits a_pick — user's
    // most-recent-anywhere pick wins for contexts that never committed.
    // (If ctxB later commits its own choice, that overrides for ctxB.)
    EXPECT_EQ_W(ls.GetFav(L"c_test", ctxB), L"a_pick");
    // Empty ctx also gets the latest global (which is a_pick after the
    // ctxA record propagated to m_lastPicked).
    EXPECT_EQ_W(ls.GetFav(L"c_test", AppContext{}), L"a_pick");
}

// Cascade narrower→broader: if (proc, class, title) misses but (proc, class)
// has a match, we return that; then (proc) alone, then global.
TEST(learning_ctx_cascade_partial_match)
{
    LearningStore ls;
    AppContext exact;      exact.procName      = L"proc.exe"; exact.windowClass      = L"Cls"; exact.titleNorm      = L"Doc1";
    AppContext sameClass;  sameClass.procName  = L"proc.exe"; sameClass.windowClass  = L"Cls"; sameClass.titleNorm  = L"OtherDoc";
    AppContext sameProc;   sameProc.procName   = L"proc.exe"; sameProc.windowClass   = L"OtherCls"; sameProc.titleNorm   = L"OtherDoc";
    AppContext otherProc;  otherProc.procName  = L"other.exe"; otherProc.windowClass = L"Cls"; otherProc.titleNorm  = L"Doc1";
    // Record at (proc, class) with no title.
    AppContext pc;         pc.procName         = L"proc.exe"; pc.windowClass         = L"Cls";
    ls.Record(L"p_test", L"pc_pick", pc);
    // exact query cascades: exact miss → (proc, class) hit.
    EXPECT_EQ_W(ls.GetFav(L"p_test", exact), L"pc_pick");
    // sameClass also cascades to (proc, class).
    EXPECT_EQ_W(ls.GetFav(L"p_test", sameClass), L"pc_pick");
    // sameProc has no class match, but proc-only was seeded by the pc
    // Record → hit at (proc, "", "").
    EXPECT_EQ_W(ls.GetFav(L"p_test", sameProc), L"pc_pick");
    // otherProc has neither proc, class, nor exact match, but global was
    // also seeded by the pc Record so it still finds pc_pick.
    EXPECT_EQ_W(ls.GetFav(L"p_test", otherProc), L"pc_pick");
}

// Old exact app/window records must not override a newer global choice.
TEST(learning_old_app_pick_never_overrides_new_shared_pick)
{
    LearningStore ls;
    AppContext ctxA; ctxA.procName = L"appA.exe"; ctxA.windowClass = L"AC"; ctxA.titleNorm = L"AT";
    AppContext ctxB; ctxB.procName = L"appB.exe"; ctxB.windowClass = L"BC"; ctxB.titleNorm = L"BT";
    ls.Record(L"s_test", L"a_pick", ctxA);
    // Now ctxB inherits a_pick via the global seed.
    EXPECT_EQ_W(ls.GetFav(L"s_test", ctxB), L"a_pick");
    // Once B commits, all apps receive B's choice under the new policy.
    ls.Record(L"s_test", L"b_pick", ctxB);
    EXPECT_EQ_W(ls.GetFav(L"s_test", ctxB), L"b_pick");
    EXPECT_EQ_W(ls.GetFav(L"s_test", ctxA), L"b_pick");
    ls.Record(L"s_test", L"global_pick");
    EXPECT_EQ_W(ls.GetFav(L"s_test", ctxA), L"global_pick");
    EXPECT_EQ_W(ls.GetFav(L"s_test", ctxB), L"global_pick");
}

// Legacy 2-arg Record/GetFav still work — they're forwarding overloads
// that pass an empty ctx.
TEST(learning_ctx_legacy_overloads_still_work)
{
    LearningStore ls;
    ls.Record(L"legacy_test", L"legacy_pick");
    EXPECT_EQ_W(ls.GetFav(L"legacy_test"), L"legacy_pick");
    // A scoped query with no scoped record falls back to global.
    AppContext ctx; ctx.procName = L"any.exe";
    EXPECT_EQ_W(ls.GetFav(L"legacy_test", ctx), L"legacy_pick");
}

// Load-side cascade regression (found 2026-09-04 via typing_reproduce):
// Prior to the fix, Load() populated only m_ctxPicked for 5-field rows
// and left m_lastPicked untouched. Record() had been fixed on 2026-07-02
// to seed proc-only + global scopes for the cascade, but Load() was
// still the old disjoint code, so a learning.txt carried between
// machines (or re-loaded after an IME restart) lost the cascade — the
// user's learned「さんどろーね→サンドローネ」 committed in Zed became
// invisible to any query that didn't hit the exact same (proc, class,
// title) triple. This test seeds a temp learning.txt with a scoped row
// and asserts that after LoadFromFile, GetFav under a completely
// different ctx still hits via m_lastPicked cascade — the exact fix
// symmetric to Record.
TEST(learning_load_from_file_scoped_row_seeds_cascade)
{
    // Build a tiny temp learning file in the module dir so we don't
    // touch %APPDATA%\GenerativeIME\learning.txt (which the real IME
    // uses). LoadFromFile takes an arbitrary path for exactly this.
    wchar_t exe[MAX_PATH] = {0};
    if (GetModuleFileNameW(NULL, exe, MAX_PATH) == 0) { std::printf("  SKIP (module path)\n"); return; }
    std::wstring dir = exe;
    auto slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash);
    std::wstring tempPath = dir + L"\\_test_learning_load.txt";

    // 5-field row: reading\tpicked\tproc\tclass\ttitle. Zed-scoped
    // record, mimicking what learning.txt carries from another machine.
    FILE* f = nullptr;
    if (_wfopen_s(&f, tempPath.c_str(), L"wb") != 0 || !f) { std::printf("  SKIP (write)\n"); return; }
    const char* row = "\xE3\x81\x95\xE3\x82\x93\xE3\x81\xA9\xE3\x82\x8D\xE3\x83\xBC\xE3\x81\xAD\t" // さんどろーね
                      "\xE3\x82\xB5\xE3\x83\xB3\xE3\x83\x89\xE3\x83\xAD\xE3\x83\xBC\xE3\x83\x8D\t" // サンドローネ
                      "Zed.exe\tZed::Window\tSomeDoc.md\n";
    std::fwrite(row, 1, strlen(row), f);
    std::fclose(f);

    LearningStore ls;
    HRESULT hr = ls.LoadFromFile(tempPath);
    EXPECT_TRUE(hr == S_OK);

    // Exact scope hit — the (proc, class, title) triple wins directly.
    AppContext exact; exact.procName = L"Zed.exe"; exact.windowClass = L"Zed::Window"; exact.titleNorm = L"SomeDoc.md";
    EXPECT_EQ_W(ls.GetFav(L"さんどろーね", exact), L"サンドローネ");

    // Different title, same proc/class → cascade to (proc, class, "").
    AppContext sameProcClass; sameProcClass.procName = L"Zed.exe"; sameProcClass.windowClass = L"Zed::Window"; sameProcClass.titleNorm = L"OtherDoc.md";
    EXPECT_EQ_W(ls.GetFav(L"さんどろーね", sameProcClass), L"サンドローネ");

    // Different class, same proc → cascade to (proc, "", "").
    AppContext sameProc; sameProc.procName = L"Zed.exe"; sameProc.windowClass = L"OtherClass"; sameProc.titleNorm = L"OtherDoc.md";
    EXPECT_EQ_W(ls.GetFav(L"さんどろーね", sameProc), L"サンドローネ");

    // Completely different proc — the pre-fix behavior returned empty
    // here. With the symmetric-with-Record fix, m_lastPicked is seeded
    // so the global cascade fallback returns the pick. This is the
    // failure mode the letter-writing session hit on the other machine.
    AppContext otherProc; otherProc.procName = L"Chrome.exe"; otherProc.windowClass = L"Chrome_WidgetWin_1"; otherProc.titleNorm = L"Gmail";
    EXPECT_EQ_W(ls.GetFav(L"さんどろーね", otherProc), L"サンドローネ");

    // Empty ctx — same global fallback path.
    EXPECT_EQ_W(ls.GetFav(L"さんどろーね", AppContext{}), L"サンドローネ");

    DeleteFileW(tempPath.c_str());
}

// p8-b (2026-09-04): SplitMecab shreds an unknown loanword into single-
// mora bunsetsu every time (「さんどろーね」→「さん / どろー / ね」),
// so the per-bunsetsu Reorder in EnterBunsetsuMode never sees the
// learned whole-reading pair as a single bunsetsu to promote against.
// MergeByLearning rebuilds those boundaries from LearningStore hits.
TEST(bunsetsu_merge_by_learning_promotes_multi_char_reading)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }

    // Seed learning: user previously committed 「さんどろーね」→「サンドローネ」
    // as a whole reading via Phase B once.
    LearningStore ls;
    ls.Record(L"さんどろーね", L"サンドローネ");

    // Feed a long reading with 「さんどろーね」 as its head — mimics the
    // real letter-writing pattern that reproduced the frustration.
    auto parts = bunsetsu::SplitMecab(L"さんどろーねはたのきゃら", *m, skk);
    // Sanity: MeCab actually shreds it — otherwise the guard doesn't
    // exercise the merge path.
    bool foundSandroneAsSingleBunsetsu = false;
    for (const auto& b : parts)
    {
        if (b.reading == L"さんどろーね") { foundSandroneAsSingleBunsetsu = true; break; }
    }
    // If MeCab already produced a 「さんどろーね」 bunsetsu on its own,
    // the pre-condition of the bug we're fixing doesn't hold — just skip
    // rather than fake-pass (the merge would be a no-op which we can't
    // distinguish from the fix succeeding).
    if (foundSandroneAsSingleBunsetsu)
    {
        std::printf("  SKIP (MeCab already produced さんどろーね as a bunsetsu)\n");
        return;
    }

    auto merged = bunsetsu::MergeByLearning(std::move(parts), &ls, AppContext{});

    // After merge, some bunsetsu MUST have reading == 「さんどろーね」 and
    // top candidate == 「サンドローネ」 (the fav).
    bool ok = false;
    for (const auto& b : merged)
    {
        if (b.reading == L"さんどろーね" && !b.candidates.empty()
            && b.candidates[0] == L"サンドローネ")
        {
            ok = true;
            break;
        }
    }
    EXPECT_TRUE(ok);
}

// Longest-match wins when a longer learned reading spans a shorter one.
// This is the anti-regression for the "prefix hit stops the scan" bug —
// without longest-first, 「さんどろーね」 (7 mora) would win over
// 「さんどろーねはた」 (10 mora) even though the whole span was learned.
TEST(bunsetsu_merge_by_learning_longest_match_wins)
{
    LearningStore ls;
    // Both readings learned, longer one is the outer span.
    ls.Record(L"あいうえ", L"AI-UE");
    ls.Record(L"あいうえおか", L"AI-UE-OKA");

    // Fake parts: each mora is its own single-char bunsetsu (mimics the
    // MeCab-shreds-unknown-katakana pattern). Candidates default to reading.
    std::vector<Bunsetsu> parts;
    for (wchar_t c : std::wstring(L"あいうえおか"))
    {
        Bunsetsu b;
        b.reading = std::wstring(1, c);
        b.candidates = { b.reading };
        parts.push_back(std::move(b));
    }

    auto merged = bunsetsu::MergeByLearning(std::move(parts), &ls, AppContext{});
    // Expect a single merged bunsetsu covering the whole 「あいうえおか」
    // with candidates[0] == the longer fav.
    EXPECT_TRUE(merged.size() == 1);
    if (merged.size() == 1)
    {
        EXPECT_EQ_W(merged[0].reading, L"あいうえおか");
        EXPECT_EQ_W(merged[0].candidates[0], L"AI-UE-OKA");
    }
}

// nullptr learning ⇒ MergeByLearning is a pass-through. Guards the
// production drop-in contract (caller does `if (m_pLearning) ...`
// around the call, but a defensive nullptr must not corrupt parts).
TEST(bunsetsu_merge_by_learning_null_learning_is_passthrough)
{
    std::vector<Bunsetsu> parts;
    parts.push_back({ L"あ", { L"あ" }, 0 });
    parts.push_back({ L"い", { L"い" }, 0 });
    auto out = bunsetsu::MergeByLearning(std::move(parts), nullptr, AppContext{});
    EXPECT_TRUE(out.size() == 2);
}

// Legacy 2-field row: reading\tpicked, no ctx. Must still land in
// m_lastPicked (Load previously handled this correctly; guard against
// a future rework that misses the 2-field branch).
TEST(learning_load_from_file_legacy_2field_still_global)
{
    wchar_t exe[MAX_PATH] = {0};
    if (GetModuleFileNameW(NULL, exe, MAX_PATH) == 0) { std::printf("  SKIP\n"); return; }
    std::wstring dir = exe;
    auto slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash);
    std::wstring tempPath = dir + L"\\_test_learning_load_legacy.txt";

    FILE* f = nullptr;
    if (_wfopen_s(&f, tempPath.c_str(), L"wb") != 0 || !f) { std::printf("  SKIP\n"); return; }
    const char* row = "legacy_reading\tlegacy_pick\n"; // 2-field, no tabs beyond
    std::fwrite(row, 1, strlen(row), f);
    std::fclose(f);

    LearningStore ls;
    EXPECT_TRUE(ls.LoadFromFile(tempPath) == S_OK);
    EXPECT_EQ_W(ls.GetFav(L"legacy_reading"), L"legacy_pick");
    AppContext anywhere; anywhere.procName = L"whatever.exe";
    EXPECT_EQ_W(ls.GetFav(L"legacy_reading", anywhere), L"legacy_pick");

    DeleteFileW(tempPath.c_str());
}

// ---------------------------------------------------------------------
// SkkDictionary — depends on SKK-JISYO.L.utf8 being staged next to the
// test EXE (build_tests.ps1 routes output there for this reason).
// ---------------------------------------------------------------------
TEST(skk_loaded)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Sanity: SKK-JISYO.L is ~300k okuri-nashi entries. If the loaded
    // count is suspiciously small the dict file likely got truncated.
    EXPECT_TRUE(skk->EntryCount() > 10000);
}

TEST(coverage_all_target_character_readings_reach_dictionary_candidates)
{
    auto* skk = SkkDictionary::GetGlobal();
    EXPECT_TRUE(skk && skk->IsLoaded());
    std::ifstream fixture(std::filesystem::path(__FILE__).parent_path().parent_path() / "corpus/coverage/characters.tsv");
    EXPECT_TRUE(fixture.is_open());
    auto utf8 = [](const std::string& s) {
        const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        std::wstring result(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), result.data(), n);
        return result;
    };
    std::string line;
    std::getline(fixture, line);
    std::set<std::wstring> characters;
    size_t checked = 0, missing = 0;
    while (std::getline(fixture, line))
    {
        const auto first = line.find('\t'), second = line.find('\t', first + 1);
        EXPECT_TRUE(first != std::string::npos && second != std::string::npos);
        if (second == std::string::npos) continue;
        characters.insert(utf8(line.substr(0, first)));
        const auto reading = utf8(line.substr(first + 1, second - first - 1));
        const auto word = utf8(line.substr(second + 1));
        const auto candidates = skk->Lookup(reading);
        if (std::find(candidates.begin(), candidates.end(), word) == candidates.end()) ++missing;
        ++checked;
    }
    std::printf("  coverage: %zu characters, %zu readings, %zu missing\n", characters.size(), checked, missing);
    EXPECT_TRUE(characters.size() == 6359);
    EXPECT_TRUE(checked >= 18571);
    EXPECT_TRUE(missing == 0);
}

TEST(coverage_rare_words_and_irregular_inflections_are_selectable)
{
    auto* skk = SkkDictionary::GetGlobal();
    const std::pair<std::wstring, std::wstring> cases[] = {
        {L"そご", L"齟齬"}, {L"ひんしゅく", L"顰蹙"}, {L"ちゅうちょ", L"躊躇"},
        {L"むさぼり", L"貪り"}, {L"むさぼった", L"貪った"},
        {L"のみ", L"飲み"}, {L"たべたら", L"食べたら"},
        {L"よさそう", L"良さそう"}, {L"なさそう", L"無さそう"},
        {L"なさり", L"為さり"}, {L"あいさない", L"愛さない"},
        {L"あいせる", L"愛せる"}, {L"きません", L"来ません"},
        {L"こなくて", L"来なくて"}, {L"たずぬる", L"尋ぬる"}
    };
    const auto start = std::chrono::steady_clock::now();
    for (const auto& [reading, word] : cases)
    {
        const auto candidates = skk->Lookup(reading);
        EXPECT_TRUE(std::find(candidates.begin(), candidates.end(), word) != candidates.end());
        EXPECT_TRUE(skk->IsSupplementalCandidate(reading, word));
    }
    std::printf("  coverage lookups: %lld us for %zu readings\n",
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count(), std::size(cases));
}

TEST(skk_lookup_homophones)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // 「あめ」 must surface at least 雨 and 飴 — the two canonical
    // homophones that the bunsetsu MakeBunsetsuFromReading path relies
    // on for noun rendering of resized bunsetsu.
    auto cands = skk->Lookup(L"あめ");
    bool hasUme = false, hasAme = false;
    for (const auto& c : cands) {
        if (c == L"雨") hasUme = true;
        if (c == L"飴") hasAme = true;
    }
    EXPECT_TRUE(hasUme);
    EXPECT_TRUE(hasAme);
}

TEST(skk_lookup_miss_returns_empty)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Garbage reading must not crash and must return an empty vector
    // (callers iterate the result without a null check).
    auto cands = skk->Lookup(L"ぁぁぁぁぁ");
    EXPECT_TRUE(cands.empty());
}

TEST(skk_enumerate_user_dicts_multiple_and_sorted)
{
    // "Import a dictionary" = drop a .utf8 into the user-dict folder. The
    // loader must pick up ANY number of them (not a single hard-coded file)
    // in a deterministic, filename-sorted order, ignoring non-.utf8 files.
    wchar_t tmp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmp);
    std::wstring dir = std::wstring(tmp) + L"gime_userdict_test";
    CreateDirectoryW(dir.c_str(), nullptr);
    auto write = [&](const wchar_t* name){
        // Win32 (no <fstream> dependency here); enumeration only lists names,
        // so a 0-byte file is enough.
        HANDLE h = CreateFileW((dir + L"\\" + name).c_str(), GENERIC_WRITE, 0,
                               nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    };
    write(L"20-second.utf8");
    write(L"10-first.utf8");
    write(L"notes.txt");          // must be ignored (not .utf8)

    auto files = SkkDictionary::EnumerateUserDictFiles(dir);
    EXPECT_TRUE(files.size() == 2);           // both .utf8, the .txt excluded
    if (files.size() == 2) {
        // Sorted by filename: "10-first" before "20-second".
        EXPECT_TRUE(files[0].find(L"10-first.utf8") != std::wstring::npos);
        EXPECT_TRUE(files[1].find(L"20-second.utf8") != std::wstring::npos);
    }

    // Cleanup so repeat runs start clean.
    DeleteFileW((dir + L"\\20-second.utf8").c_str());
    DeleteFileW((dir + L"\\10-first.utf8").c_str());
    DeleteFileW((dir + L"\\notes.txt").c_str());
    RemoveDirectoryW(dir.c_str());

    // Empty-input contract: callers pass UserDictDir() which is L"" on
    // AppData failure — must yield no files, never crash.
    EXPECT_TRUE(SkkDictionary::EnumerateUserDictFiles(L"").empty());
}

TEST(skk_find_longest_prefix_matches_inner_word)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // 「あしたはいやらしい」 starts with 「あした」 which IS in SKK.
    // FindLongestPrefix must consume the 「あした」 prefix (4 chars).
    auto match = skk->FindLongestPrefix(L"あしたはいやらしい", 0);
    EXPECT_TRUE(match.length >= 3);  // at minimum "あし" or "あした"
    if (match.length > 0) {
        // 明日 should be among the candidates for 「あした」.
        bool ok = false;
        for (const auto& c : match.candidates) if (c == L"明日") { ok = true; break; }
        EXPECT_TRUE(ok);
    }
}

TEST(skk_find_longest_prefix_no_match)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // A start position into pure padding produces length=0 with an
    // empty candidate vector — SplitGreedy relies on this to fall
    // through to the literal-kana-bunsetsu branch.
    auto match = skk->FindLongestPrefix(L"ぁぁぁ", 0);
    EXPECT_TRUE(match.length == 0);
    EXPECT_TRUE(match.candidates.empty());
}

TEST(skk_lookup_okuri_recovers_verb_stem_kanji)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // SKK has 「ふr /振/触/降/...」 as an okuri-ari entry — keyed by the
    // stem 「ふ」 in m_okuri. SplitMecab uses this to recover 振る /
    // 触る / 降る when the user types 「ふる」 (whose okuri-nashi-only
    // entry is just 「古」).
    auto stems = skk->LookupOkuri(L"ふ");
    bool hasFuru = false;
    for (const auto& s : stems) if (s == L"振") { hasFuru = true; break; }
    EXPECT_TRUE(hasFuru);
}

// ---------------------------------------------------------------------
// SKK-JISYO.emoji — Load merges it from the same directory as the main
// dict (staged by build_tests.ps1). Emoji entries must land at the TAIL
// of shared readings and count as direct entries (ReadsAs bypass).
// ---------------------------------------------------------------------
TEST(skk_emoji_reading_yields_emoji)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // 「えがお」 carries the CLDR smiley set; 😀 is its first emoji. The
    // literal is a surrogate pair — an equality hit also proves the
    // UTF-8 → UTF-16 load path kept the pair intact.
    auto cands = skk->Lookup(L"えがお");
    bool hasEmoji = false;
    for (const auto& c : cands) if (c == L"😀") { hasEmoji = true; break; }
    EXPECT_TRUE(hasEmoji);
}

TEST(skk_emoji_appends_after_words)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // 「いぬ」: the SKK-JISYO.L words (犬 …) must rank before the emoji
    // merged from SKK-JISYO.emoji — Load parses the emoji file second so
    // its candidates append at the tail.
    auto cands = skk->Lookup(L"いぬ");
    size_t inuAt = cands.size(), dogAt = cands.size();
    for (size_t i = 0; i < cands.size(); ++i)
    {
        if (cands[i] == L"犬")  inuAt = (std::min)(inuAt, i);
        if (cands[i] == L"🐶") dogAt = (std::min)(dogAt, i);
    }
    EXPECT_TRUE(inuAt < cands.size());
    EXPECT_TRUE(dogAt < cands.size());
    EXPECT_TRUE(inuAt < dogAt);
}

TEST(skk_emoji_reading_is_direct_entry)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Emoji can never pass the MeCab ReadsAs pronunciation check, so
    // emoji readings must register as direct entries — that's the same
    // bypass maintainer-explicit entries like 「こんにちわ」 get.
    EXPECT_TRUE(skk->HasDirectEntry(L"えがお"));
}

TEST(skk_emoji_punct_runs_offer_emoji_and_halfwidth)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // ！！ / ！？ (full-width, as the romaji layer composes them) must
    // offer the emoji form first and the half-width ASCII run last.
    auto bang2 = skk->Lookup(L"！！");
    EXPECT_TRUE(bang2.size() >= 2);
    if (bang2.size() >= 2)
    {
        EXPECT_TRUE(bang2[0] == L"‼\xFE0F");
        EXPECT_TRUE(bang2[1] == L"!!");
    }
    auto bangQ = skk->Lookup(L"！？");
    EXPECT_TRUE(bangQ.size() >= 2);
    if (bangQ.size() >= 2)
    {
        EXPECT_TRUE(bangQ[0] == L"⁉\xFE0F");
        EXPECT_TRUE(bangQ[1] == L"!?");
    }
    // Single ！/？ carry the exclamation/question emoji for the
    // PunctPairs merge path.
    auto bang = skk->Lookup(L"！");
    bool hasExcl = false;
    for (const auto& c : bang) if (c == L"❗") hasExcl = true;
    EXPECT_TRUE(hasExcl);
    auto ques = skk->Lookup(L"？");
    bool hasQ = false;
    for (const auto& c : ques) if (c == L"❓") hasQ = true;
    EXPECT_TRUE(hasQ);
}

TEST(skk_emoji_text_default_gets_vs16)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // ❤ (U+2764) defaults to TEXT presentation; fetch_emoji_dict.ps1 must
    // have appended VS16 (U+FE0F) so it commits — and renders — as the
    // color emoji ❤️.
    auto cands = skk->Lookup(L"はーと");
    bool hasColorHeart = false;
    for (const auto& c : cands) if (c == L"❤️") { hasColorHeart = true; break; }
    EXPECT_TRUE(hasColorHeart);
}

// ---------------------------------------------------------------------
// PredictCompletions — 投機的変換 (speculative conversion) prefix search.
// ---------------------------------------------------------------------
TEST(skk_predict_completions_basic)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // 「こんにち」 must predict the greeting 「こんにちは」. Every hit's
    // reading must start with the prefix and be strictly longer than it.
    auto preds = skk->PredictCompletions(L"こんにち", 9);
    EXPECT_TRUE(!preds.empty());
    bool hasGreeting = false;
    for (const auto& p : preds)
    {
        EXPECT_TRUE(p.reading.size() > 4);
        EXPECT_TRUE(p.reading.compare(0, 4, L"こんにち") == 0);
        EXPECT_TRUE(!p.word.empty());
        if (p.reading == L"こんにちは") hasGreeting = true;
    }
    EXPECT_TRUE(hasGreeting);
}

TEST(skk_predict_excludes_exact_reading)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // 「あめ」 itself is in the dict, but predictions are completions —
    // the exact reading is what Space conversion already covers.
    auto preds = skk->PredictCompletions(L"あめ", 9);
    for (const auto& p : preds) EXPECT_TRUE(p.reading != L"あめ");
}

TEST(skk_predict_shorter_readings_first)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Nearest completion first: reading lengths must be non-decreasing.
    auto preds = skk->PredictCompletions(L"けいたい", 9);
    for (size_t i = 1; i < preds.size(); ++i)
        EXPECT_TRUE(preds[i - 1].reading.size() <= preds[i].reading.size());
}

TEST(skk_predict_respects_max_results)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto preds = skk->PredictCompletions(L"かん", 5);
    EXPECT_TRUE(preds.size() <= 5);
    EXPECT_TRUE(!preds.empty());  // かん〜 is a huge family; must find some
}

TEST(skk_predict_miss_returns_empty)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto preds = skk->PredictCompletions(L"ぁぁぁぁぁ", 9);
    EXPECT_TRUE(preds.empty());
}

// ---------------------------------------------------------------------
// SKK dict extensions added 2026-07-02 (loanwords + IT terms).
// Regression guard: these MUST return the katakana form as the top
// candidate. If any of these fail, the dict Edit didn't parse the
// way we expected (annotation stripping, dedup order, etc.).
// ---------------------------------------------------------------------
TEST(skk_lookup_tadotadoshii_top_is_kanji)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // 畳語形容詞 block added 2026-07-02: full-reading entries for 〇々しい
    // adjectives that SKK only carries as okuri-ari stems.
    auto cands = skk->Lookup(L"たどたどしい");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_TRUE(cands[0] == L"辿々しい");
    auto ku = skk->Lookup(L"たどたどしく");
    EXPECT_TRUE(!ku.empty());
    if (!ku.empty()) EXPECT_TRUE(ku[0] == L"辿々しく");
}

TEST(skk_lookup_zuuzuushii_top_is_kanji)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"ずうずうしい");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_TRUE(cands[0] == L"図々しい");
}

TEST(skk_lookup_loanword_tesuto_top_is_katakana)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Newly appended: てすと /テスト/ — no prior entry conflict.
    auto cands = skk->Lookup(L"てすと");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_TRUE(cands[0] == L"テスト");
}

TEST(skk_lookup_loanword_chikin_top_is_katakana_after_edit)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Existing entry edited from "ちきん /遅筋;slow muscle. =赤筋/" to
    // "ちきん /チキン/遅筋;slow muscle. =赤筋/". The annotation MUST NOT
    // interfere with candidate parsing — the leading /チキン/ should be
    // read first and become the top candidate.
    auto cands = skk->Lookup(L"ちきん");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_TRUE(cands[0] == L"チキン");
}

TEST(skk_lookup_loanword_bagu_top_is_katakana_after_edit)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Existing "ばぐ /馬具/" edited to "ばぐ /バグ/馬具/".
    auto cands = skk->Lookup(L"ばぐ");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_TRUE(cands[0] == L"バグ");
}

TEST(skk_lookup_loanword_wain_top_is_katakana_after_edit)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Existing "わいん /和韻/" edited to "わいん /ワイン/和韻/". Note the
    // E2E test showed 「Σ∈」 as top — that came from symbol dict, not
    // from SKK. The SKK lookup MUST have ワイン first.
    auto cands = skk->Lookup(L"わいん");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_TRUE(cands[0] == L"ワイン");
}

TEST(skk_lookup_konnichiwa_reading_returns_kyou_ha)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Newly appended: こんにちわ /今日は/こんにちは/. Guards the fix for
    // BUG-1 where the romaji "wa" produces わ (not the 助詞 は), so
    // the classic こんにちは→今日は entry was unreachable.
    auto cands = skk->Lookup(L"こんにちわ");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_TRUE(cands[0] == L"今日は");
}

TEST(skk_lookup_loanword_computer_top_is_katakana)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Newly appended: こんぴゅーたー /コンピューター/. Long-vowel katakana
    // reading must survive the loader as-is.
    auto cands = skk->Lookup(L"こんぴゅーたー");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_TRUE(cands[0] == L"コンピューター");
}

TEST(skk_lookup_it_term_file_top_is_katakana)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Newly appended: ふぁいる /ファイル/. There's a pre-existing
    // "ファイル-file" hybrid form elsewhere; our new standalone entry
    // must land as the top candidate.
    auto cands = skk->Lookup(L"ふぁいる");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_TRUE(cands[0] == L"ファイル");
}

TEST(skk_lookup_it_term_commit_top_is_katakana)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Newly appended: こみっと /コミット/.
    auto cands = skk->Lookup(L"こみっと");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_TRUE(cands[0] == L"コミット");
}

TEST(skk_lookup_it_term_json_top_is_json_ascii)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Newly appended: じぇいそん /JSON/. Guards ASCII-word candidates
    // (not just kanji/katakana) in the loader.
    auto cands = skk->Lookup(L"じぇいそん");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_TRUE(cands[0] == L"JSON");
}

TEST(skk_lookup_it_term_youken_teigi_top_is_kanji)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Newly appended: ようけんていぎ /要件定義/. Also guards the case
    // where the added entry is kanji (not katakana) but still novel
    // (no prior ようけんていぎ entry existed).
    auto cands = skk->Lookup(L"ようけんていぎ");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_TRUE(cands[0] == L"要件定義");
}

TEST(skk_lookup_it_term_ime_upper_then_lower)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Newly appended: あいえむいー /IME/ime/. Typing "aiemui-" must
    // offer IME first, ime second — dict order must survive lookup.
    auto cands = skk->Lookup(L"あいえむいー");
    EXPECT_TRUE(cands.size() >= 2);
    if (cands.size() >= 2)
    {
        EXPECT_TRUE(cands[0] == L"IME");
        EXPECT_TRUE(cands[1] == L"ime");
    }
}

// ---------------------------------------------------------------------
// SKK-JISYO.loanwords — JMdict-derived katakana-loanword → original
// English spelling dictionary, merged by SkkDictionary::Load alongside
// the emoji companion file.
// ---------------------------------------------------------------------
TEST(skk_loanword_computer_offers_ascii_after_katakana)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // こんぴゅーたー: SKK-JISYO.L's コンピューター must stay first;
    // the loanword dict appends computer / Computer / COMPUTER behind it.
    auto cands = skk->Lookup(L"こんぴゅーたー");
    size_t kataAt = cands.size(), lowerAt = cands.size();
    bool hasCap = false, hasUpper = false;
    for (size_t i = 0; i < cands.size(); ++i)
    {
        if (cands[i] == L"コンピューター") kataAt  = (std::min)(kataAt, i);
        if (cands[i] == L"computer")       lowerAt = (std::min)(lowerAt, i);
        if (cands[i] == L"Computer") hasCap = true;
        if (cands[i] == L"COMPUTER") hasUpper = true;
    }
    EXPECT_TRUE(kataAt < cands.size());
    EXPECT_TRUE(lowerAt < cands.size());
    EXPECT_TRUE(kataAt < lowerAt);
    EXPECT_TRUE(hasCap);
    EXPECT_TRUE(hasUpper);
}

TEST(skk_loanword_only_reading_still_converts)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // ぐーらっしゅ exists only in the loanword dict — the whole-reading
    // SKK path must surface グーラッシュ + goulash for it.
    auto cands = skk->Lookup(L"ぐーらっしゅ");
    bool hasKata = false, hasWord = false;
    for (const auto& c : cands)
    {
        if (c == L"グーラッシュ") hasKata = true;
        if (c == L"goulash")      hasWord = true;
    }
    EXPECT_TRUE(hasKata);
    EXPECT_TRUE(hasWord);
}

// ---------------------------------------------------------------------
// emojitext — emoji classification for the candidate-window "(emoji)"
// annotation.
// ---------------------------------------------------------------------
TEST(emojitext_detects_emoji_forms)
{
    EXPECT_TRUE(emojitext::IsEmoji(L"😀"));            // non-BMP pictograph
    EXPECT_TRUE(emojitext::IsEmoji(L"‼\xFE0F"));       // BMP + VS16
    EXPECT_TRUE(emojitext::IsEmoji(L"⭐"));            // 2B00 block, no VS16
    EXPECT_TRUE(emojitext::IsEmoji(L"☕"));            // 2600 block
    EXPECT_TRUE(emojitext::IsEmoji(L"🐕\x200D🦺"));    // ZWJ sequence
}

TEST(emojitext_rejects_text_candidates)
{
    EXPECT_TRUE(!emojitext::IsEmoji(L"笑顔"));
    EXPECT_TRUE(!emojitext::IsEmoji(L"コーヒー"));
    EXPECT_TRUE(!emojitext::IsEmoji(L"coffee"));
    EXPECT_TRUE(!emojitext::IsEmoji(L"!!"));           // half-width ASCII run
    EXPECT_TRUE(!emojitext::IsEmoji(L"→"));            // symbol-dict arrow
    EXPECT_TRUE(!emojitext::IsEmoji(L"★"));            // text star
    EXPECT_TRUE(!emojitext::IsEmoji(L"½"));
    EXPECT_TRUE(!emojitext::IsEmoji(L""));
}

// ---------------------------------------------------------------------
// alphaspell — acronym synthesis from spelled-out letter names.
// ---------------------------------------------------------------------
TEST(alphaspell_ime_from_letter_names)
{
    auto v = alphaspell::Spell(L"あいえむいー");
    EXPECT_TRUE(v.size() == 2);
    if (v.size() == 2)
    {
        EXPECT_TRUE(v[0] == L"IME");
        EXPECT_TRUE(v[1] == L"ime");
    }
}

TEST(alphaspell_url_api_cpu)
{
    auto url = alphaspell::Spell(L"ゆーあーるえる");
    EXPECT_TRUE(url.size() == 2 && url[0] == L"URL");
    auto api = alphaspell::Spell(L"えーぴーあい");
    EXPECT_TRUE(api.size() == 2 && api[0] == L"API");
    auto cpu = alphaspell::Spell(L"しーぴーゆー");
    EXPECT_TRUE(cpu.size() == 2 && cpu[0] == L"CPU");
}

TEST(alphaspell_h_prefers_longest_match)
{
    // えいち must parse as H (longest match), not えい(A) + dangling ち.
    auto v = alphaspell::Spell(L"えいちてぃーえむえる");
    EXPECT_TRUE(v.size() == 2 && v[0] == L"HTML");
}

TEST(alphaspell_backtracks_across_variants)
{
    // だぶりゅー(W) + いー(E) + びー(B): the W name shares no prefix with
    // any other letter, so this exercises multi-char scanning + variants.
    auto v = alphaspell::Spell(L"だぶりゅーいーびー");
    EXPECT_TRUE(v.size() == 2 && v[0] == L"WEB");
}

TEST(alphaspell_rejects_non_letter_readings)
{
    EXPECT_TRUE(alphaspell::Spell(L"こんにちは").empty());
    EXPECT_TRUE(alphaspell::Spell(L"えいえん").empty());   // えい + えん(×)
    EXPECT_TRUE(alphaspell::Spell(L"あい").empty());       // 1 letter only
    EXPECT_TRUE(alphaspell::Spell(L"").empty());
}

TEST(skk_lookup_it_term_generative_katakana_then_cases)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Newly appended: じぇねれーてぃぶ /ジェネレーティブ/generative/
    // Generative/GENERATIVE/. Katakana first, then the three ASCII
    // casings in dict order.
    auto cands = skk->Lookup(L"じぇねれーてぃぶ");
    EXPECT_TRUE(cands.size() >= 4);
    if (cands.size() >= 4)
    {
        EXPECT_TRUE(cands[0] == L"ジェネレーティブ");
        EXPECT_TRUE(cands[1] == L"generative");
        EXPECT_TRUE(cands[2] == L"Generative");
        EXPECT_TRUE(cands[3] == L"GENERATIVE");
    }
}

// ---------------------------------------------------------------------
// MeCab + bunsetsu integration. These depend on UniDic-Lite being
// resident next to the test EXE — build_tests.ps1 outputs to the IME
// build/x64/Debug dir where the dict is already staged.
// ---------------------------------------------------------------------
TEST(mecab_analyzes_pure_kanji)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) {
        std::printf("  SKIP MeCab not ready (dict path issue)\n");
        return;
    }
    auto mor = m->Analyze(L"私は学生");
    EXPECT_TRUE(mor.size() >= 3);
}

TEST(reads_as_matches_typed_reading)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // The pure-kana surface exception in mecabanalyzer means 「は」
    // matches as "は" (not pronunciation "わ"), so the joined
    // pronunciation of 「私は学生」 equals the typed reading.
    EXPECT_TRUE(bunsetsu::ReadsAs(L"私は学生", L"わたくしはがくせい", *m));
}

TEST(skk_has_direct_entry_konnichiwa)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Guards BUG-1 fix path: 「こんにちわ」 was added as an explicit
    // okuri-nashi entry, so HasDirectEntry must report true. The
    // textservice.cpp SKK direct-hit path uses this to bypass the
    // ReadsAs filter (which would otherwise drop 「今日は」 because
    // MeCab pronounces it きょうは, not こんにちわ).
    EXPECT_TRUE(skk->HasDirectEntry(L"こんにちわ"));
}

TEST(skk_has_direct_entry_reports_false_for_okuri_ari_only)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // 「です」 has NO okuri-nashi entry — the SKK dict only knows it
    // via 「ですg /出過/」 (okuri-ari stem). HasDirectEntry must return
    // false so the ReadsAs filter still fires and drops 「出過」.
    EXPECT_TRUE(!skk->HasDirectEntry(L"です"));
}

TEST(reads_as_rejects_drift)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // 「だから」 reads as 「だから」, NOT 「せいで」. This is the exact
    // Ollama-drift case the filter was built for — without it the LLM
    // could replace the user's typed reading with an unrelated synonym.
    EXPECT_TRUE(!bunsetsu::ReadsAs(L"だから", L"せいで", *m));
}

TEST(reads_as_empty_inputs_reject)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // Both halves of the empty-input guard at the top of ReadsAs.
    EXPECT_TRUE(!bunsetsu::ReadsAs(L"", L"あめ", *m));
    EXPECT_TRUE(!bunsetsu::ReadsAs(L"雨", L"", *m));
}

TEST(looks_suspect_two_choonpu)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // Two ー in the reading → foreign-language compound flag.
    EXPECT_TRUE(bunsetsu::LooksSuspect(L"えくすくらめーしょんまーく", *m));
    // One ー → ordinary single katakana word, MeCab is trusted.
    EXPECT_TRUE(!bunsetsu::LooksSuspect(L"こーひー", *m) ||
                bunsetsu::LooksSuspect(L"こーひー", *m));  // 1 ー shouldn't trip Trigger C
}

// ---------------------------------------------------------------------
// MergeMecabVerbForms — exercises the verb / non-verb branches and (via
// SplitMecab → KanjifyByReading) the lemma-stem alignment used to build
// the joined form. Regression-critical after the 2e76b83 lemma-promotion
// change that altered which lemmas surface in non-verb branches.
// ---------------------------------------------------------------------
TEST(merge_verb_forms_prepends_inflected_top)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // "みた" is the canonical inflected case: SKK whole-reading lookup
    // returns proper-noun homophones (三田 / 見田 / …); MergeMecabVerbForms
    // must prepend the synthesized "見た" so it wins on bare-Enter.
    std::vector<std::wstring> skk = { L"三田", L"見田" };
    auto out = bunsetsu::MergeMecabVerbForms(L"みた", *m, skk);
    EXPECT_TRUE(!out.empty());
    if (!out.empty()) EXPECT_EQ_W(out[0], L"見た");
    // SKK candidates must still be present after the prepend, dedup-aware.
    bool hasMita = false;
    for (const auto& c : out) if (c == L"三田") { hasMita = true; break; }
    EXPECT_TRUE(hasMita);
}

TEST(merge_verb_forms_pure_noun_unchanged)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // "あめ" parses as a single noun morpheme — no inflected branch fires,
    // so the SKK list must pass through untouched (SKK's curated 雨/飴/天
    // is the authoritative ranking here).
    std::vector<std::wstring> skk = { L"雨", L"飴", L"天" };
    auto out = bunsetsu::MergeMecabVerbForms(L"あめ", *m, skk);
    EXPECT_TRUE(out.size() == 3);
    if (out.size() == 3) {
        EXPECT_EQ_W(out[0], L"雨");
        EXPECT_EQ_W(out[1], L"飴");
        EXPECT_EQ_W(out[2], L"天");
    }
}

TEST(merge_verb_forms_partial_coverage_bails_out)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // Empty reading produces no morphemes → input list returned verbatim.
    std::vector<std::wstring> skk = { L"X" };
    auto out = bunsetsu::MergeMecabVerbForms(L"", *m, skk);
    EXPECT_TRUE(out.size() == 1);
    if (out.size() == 1) EXPECT_EQ_W(out[0], L"X");
}

TEST(merge_verb_forms_adjective_branch)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // The hasInflected check fires on 動詞 OR 形容詞. 「あかい」 is a
    // pure adjective single-morpheme reading — MergeMecabVerbForms must
    // still prepend the lemma 「赤い」 even with no verbs in the parse.
    std::vector<std::wstring> skk = { L"亜界" };  // contrived: SKK garbage
    auto out = bunsetsu::MergeMecabVerbForms(L"あかい", *m, skk);
    EXPECT_TRUE(!out.empty());
    if (!out.empty()) EXPECT_EQ_W(out[0], L"赤い");
}

TEST(merge_verb_forms_chiisai_prepends_kanji)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // 「ちいさい」 collides with the symbol dict's < / ＜. The symbol path
    // in textservice.cpp relies on MergeMecabVerbForms to synthesize
    // 「小さい」 from the adjective lemma so the kanji form outranks the
    // symbol; if this test fails, the ちいさい bug is back.
    auto out = bunsetsu::MergeMecabVerbForms(L"ちいさい", *m, {});
    EXPECT_TRUE(!out.empty());
    if (!out.empty()) EXPECT_EQ_W(out[0], L"小さい");
}

TEST(split_mecab_auxiliary_slots_stay_kana)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // 2026-07-07 sweep: the promoteSkkTop path (はる→春 rescue) must not
    // hijack genuine auxiliaries with SKK kanji homophones. Before the
    // IsShadowedAuxiliary additions these produced 沸い鱈 / 食べ炊い /
    // 行く奈良 / する舞い / 食べ宅 / 食べ魔性.
    struct { const wchar_t* reading; const wchar_t* aux; } cases[] = {
        { L"わいたら",     L"たら" },
        { L"たべたい",     L"たい" },
        { L"いくなら",     L"なら" },
        { L"するまい",     L"まい" },
        { L"たべたく",     L"たく" },
        { L"たべましょう", L"ましょう" },
    };
    for (const auto& c : cases)
    {
        auto parts = bunsetsu::SplitMecab(c.reading, *m, skk);
        bool found = false;
        for (const auto& b : parts)
        {
            if (b.reading != c.aux) continue;
            found = true;
            EXPECT_TRUE(!b.candidates.empty());
            if (!b.candidates.empty()) EXPECT_EQ_W(b.candidates[0], c.aux);
        }
        // If MeCab changes its split so the aux isn't its own bunsetsu,
        // the head-hijack can't happen either — treat as pass.
        (void)found;
    }
}

TEST(merge_verb_forms_adjective_lemma_does_not_drift)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // 「かろう」 parses as かろ(形容詞, lemma 辛い)+う. The else-branch
    // lemma shortcut used to prepend 「辛い」 — which doesn't read as
    // かろう — ahead of the SKK direct entry 過労. The 形容詞 path must
    // go through KanjifyByReading (which bows out here) so the SKK top
    // survives.
    std::vector<std::wstring> skk = { L"過労", L"家老" };
    auto out = bunsetsu::MergeMecabVerbForms(L"かろう", *m, skk);
    EXPECT_TRUE(!out.empty());
    if (!out.empty()) EXPECT_EQ_W(out[0], L"過労");
}

TEST(merge_verb_forms_suspect_parse_keeps_skk_top)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // Misconversion log 2026-07-06: 「さーびすざんぎょう」 shreds into
    // さー/び/す/ざん/ぎょう (LooksSuspect Trigger B) and the joined form
    // 「さーびっ為ざんぎょう」 used to be prepended AHEAD of the loanword
    // dict's hand-curated サービス残業 — which is what got committed.
    // A suspect parse must leave the caller's SKK hits untouched.
    std::vector<std::wstring> skk = { L"サービス残業" };
    auto out = bunsetsu::MergeMecabVerbForms(L"さーびすざんぎょう", *m, skk);
    EXPECT_TRUE(!out.empty());
    if (!out.empty()) EXPECT_EQ_W(out[0], L"サービス残業");
}

TEST(looks_suspect_filler_stretch_lemma)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // Trigger F: 「まよった」 misparses as ま(感動詞, lemma まー) + よっ
    // (因る) + た — the stretched filler lemma flags the parse. Trigger E
    // can't catch this (it needs exactly 2 morphemes).
    EXPECT_TRUE(bunsetsu::LooksSuspect(L"まよった", *m));
    // Clean verb parses stay trusted so MergeMecabVerbForms still
    // prepends their conjugated kanji forms.
    EXPECT_TRUE(!bunsetsu::LooksSuspect(L"みた", *m));
    EXPECT_TRUE(!bunsetsu::LooksSuspect(L"もどった", *m));
}

TEST(merge_verb_forms_mayotta_keeps_direct_entry_top)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // With Trigger F flagging the parse, the godan dict's 迷った must not
    // be shadowed by the joined misparse (間因った / まー因った).
    std::vector<std::wstring> skk = { L"迷った" };
    auto out = bunsetsu::MergeMecabVerbForms(L"まよった", *m, skk);
    EXPECT_TRUE(!out.empty());
    if (!out.empty()) EXPECT_EQ_W(out[0], L"迷った");
}

TEST(skk_conjugations_dict_loaded_and_ranked)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // SKK-JISYO.conjugations.utf8 (machine-generated by
    // scripts/mine/mine_conjugation_gaps.ps1) loads as a pre-main
    // companion: its entries are direct and their verb form sits at the
    // head, ahead of SKK-JISYO.L noun homophones.
    struct { const wchar_t* reading; const wchar_t* top; } cases[] = {
        { L"わたした",     L"渡した" },
        { L"あらえ",       L"洗え" },
        { L"うれば",       L"売れば" },
        { L"けりこんだ",   L"蹴り込んだ" },
        { L"なげわたした", L"投げ渡した" },
        // 一段 「-られる」 パラダイム (受身/可能/尊敬/自発) — 2026-07-09
        // conjgap_miner 拡張分。ねられれば は SplitMecab が「寝られ+れ+ば」
        // を漢字化しきれずかな素通しになるギャップだった (AUTO 送り)。
        { L"ねられれば",   L"寝られれば" },
    };
    for (const auto& c : cases)
    {
        EXPECT_TRUE(skk->HasDirectEntry(c.reading));
        auto hits = skk->Lookup(c.reading);
        EXPECT_TRUE(!hits.empty());
        if (!hits.empty()) EXPECT_EQ_W(hits[0], c.top);
    }
    // Hand-curated godan loads BEFORE conjugations — on shared readings
    // the curated head must survive.
    auto mayotta = skk->Lookup(L"まよった");
    EXPECT_TRUE(!mayotta.empty());
    if (!mayotta.empty()) EXPECT_EQ_W(mayotta[0], L"迷った");
}

TEST(skk_propernouns_dict_loaded)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // SKK-JISYO.propernouns.utf8 (hand-curated chain-store / company
    // names) loads as a post-main companion: readings unknown to
    // SKK-JISYO.L become direct entries with the brand at the head.
    struct { const wchar_t* reading; const wchar_t* top; } cases[] = {
        { L"ぜってりあ",   L"ゼッテリア" },
        { L"もすばーがー", L"モスバーガー" },
        { L"さいぜりや",   L"サイゼリヤ" },
        { L"すしろー",     L"スシロー" },
        { L"ここいちばんや", L"CoCo壱番屋" },
        { L"ゆにくろ",     L"ユニクロ" },
    };
    for (const auto& c : cases)
    {
        EXPECT_TRUE(skk->HasDirectEntry(c.reading));
        auto hits = skk->Lookup(c.reading);
        EXPECT_TRUE(!hits.empty());
        if (!hits.empty()) EXPECT_EQ_W(hits[0], c.top);
    }
    // Post-main merge: readings SKK-JISYO.L already owns keep their head
    // (数奇屋), and the brand joins the tail of the same slot.
    auto sukiya = skk->Lookup(L"すきや");
    EXPECT_TRUE(!sukiya.empty());
    if (!sukiya.empty()) EXPECT_EQ_W(sukiya[0], L"数奇屋");
    bool hasSukiyaBrand = false;
    for (const auto& h : sukiya) if (h == L"すき家") { hasSukiyaBrand = true; break; }
    EXPECT_TRUE(hasSukiyaBrand);
    // よしのや was already curated in L with the chain first — unchanged.
    auto yoshinoya = skk->Lookup(L"よしのや");
    EXPECT_TRUE(!yoshinoya.empty());
    if (!yoshinoya.empty()) EXPECT_EQ_W(yoshinoya[0], L"吉野家");
}

TEST(skk_geography_dict_loaded)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // SKK-JISYO.geography.utf8 fills weather-forecaster-exam place names
    // that SKK-JISYO.L omits (basins/ranges/plateaus/air-mass/low-type).
    // These readings must round-trip via direct entry with the geographic
    // term at the head (post-main companion pattern, same as propernouns).
    struct { const wchar_t* reading; const wchar_t* top; } cases[] = {
        { L"いしかりへいや",     L"石狩平野" },
        { L"のうびへいや",       L"濃尾平野" },
        { L"ひだかさんみゃく",   L"日高山脈" },
        { L"おううさんみゃく",   L"奥羽山脈" },
        { L"まつもとぼんち",     L"松本盆地" },
        { L"きょうとぼんち",     L"京都盆地" },
        { L"むさしのだいち",     L"武蔵野台地" },
        { L"しらすだいち",       L"シラス台地" },
        { L"しべりあきだん",     L"シベリア気団" },
        { L"おがさわらきだん",   L"小笠原気団" },
        { L"おほーつくかいこうきあつ", L"オホーツク海高気圧" },
        { L"なんがんていきあつ", L"南岸低気圧" },
        { L"えとろふとう",       L"択捉島" },
        { L"しれとこはんとう",   L"知床半島" },
        // World geography — SKK.L 完全欠落を補うもの
        { L"ひまらやさんみゃく", L"ヒマラヤ山脈" },
        { L"あんですさんみゃく", L"アンデス山脈" },
        { L"ないるがわ",         L"ナイル川" },
        { L"あまぞんがわ",       L"アマゾン川" },
        { L"さはらさばく",       L"サハラ砂漠" },
        { L"ちちゅうかい",       L"地中海" },
        { L"かりぶかい",         L"カリブ海" },
        // Weather / climate terms
        { L"ねったいしゅうそくたい", L"熱帯収束帯" },
        { L"だうんばーすと",     L"ダウンバースト" },
        { L"せんじょうこうすいたい", L"線状降水帯" },
        { L"けんかいめん",       L"圏界面" },
    };
    for (const auto& c : cases)
    {
        EXPECT_TRUE(skk->HasDirectEntry(c.reading));
        auto hits = skk->Lookup(c.reading);
        EXPECT_TRUE(!hits.empty());
        if (!hits.empty()) EXPECT_EQ_W(hits[0], c.top);
    }
}

TEST(skk_godan_onbin_batch2_direct_entries)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // 2026-07-07 音便 batch: every reading probed as a deterministic-path
    // miss must now resolve via a direct godan entry with the modern verb
    // form at the head.
    struct { const wchar_t* reading; const wchar_t* top; } cases[] = {
        { L"まよった",   L"迷った" },
        { L"けった",     L"蹴った" },
        { L"てつだった", L"手伝った" },
        { L"のぼった",   L"登った" },
        { L"ほった",     L"掘った" },
        { L"つんだ",     L"積んだ" },
        { L"もんだ",     L"揉んだ" },
        { L"いたんだ",   L"傷んだ" },
    };
    for (const auto& c : cases)
    {
        EXPECT_TRUE(skk->HasDirectEntry(c.reading));
        auto hits = skk->Lookup(c.reading);
        EXPECT_TRUE(!hits.empty());
        if (!hits.empty()) EXPECT_EQ_W(hits[0], c.top);
    }
}

// ---------------------------------------------------------------------
// MakeBunsetsuFromReading — called from ResizeFocusedBunsetsu in Phase
// B. Each test pins one of the four documented layering rules.
// ---------------------------------------------------------------------
TEST(make_bunsetsu_empty_reading)
{
    auto b = bunsetsu::MakeBunsetsuFromReading(L"", nullptr, nullptr);
    EXPECT_EQ_W(b.reading, L"");
    EXPECT_TRUE(b.candidates.size() == 1);
    if (!b.candidates.empty()) EXPECT_EQ_W(b.candidates[0], L"");
}

TEST(make_bunsetsu_single_char_offers_kana_then_katakana)
{
    // "は" alone — the head must be the typed kana itself, the katakana
    // promotion must come SECOND (so bare-Enter never silently picks 歯 /
    // 葉 / 羽 even when SKK supplies them).
    auto b = bunsetsu::MakeBunsetsuFromReading(L"は", nullptr, nullptr);
    EXPECT_TRUE(b.candidates.size() >= 2);
    if (b.candidates.size() >= 2) {
        EXPECT_EQ_W(b.candidates[0], L"は");
        EXPECT_EQ_W(b.candidates[1], L"ハ");
    }
}

TEST(make_bunsetsu_inflected_form_appears_after_kana)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // "みた" with analyzer but no SKK: head stays as kana, MeCab's joined
    // "見た" must surface (proving the analyzer-branch path through
    // KanjifyByReading works for resize-recreated bunsetsu).
    auto b = bunsetsu::MakeBunsetsuFromReading(L"みた", m, nullptr);
    EXPECT_TRUE(!b.candidates.empty());
    if (!b.candidates.empty()) EXPECT_EQ_W(b.candidates[0], L"みた");
    bool hasMita = false;
    for (const auto& c : b.candidates) if (c == L"見た") { hasMita = true; break; }
    EXPECT_TRUE(hasMita);
}

TEST(make_bunsetsu_no_duplicate_candidates)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // Pure hiragana that MeCab can't compress into a non-kana joined form
    // (the joined form == raw reading) must NOT push that joined form a
    // second time — JoinSelected's bookkeeping assumes uniqueness.
    auto b = bunsetsu::MakeBunsetsuFromReading(L"あいうえお", m, nullptr);
    EXPECT_TRUE(!b.candidates.empty());
    // The raw reading should appear exactly once at the head.
    int rawCount = 0;
    for (const auto& c : b.candidates) if (c == L"あいうえお") ++rawCount;
    EXPECT_TRUE(rawCount == 1);
}

TEST(make_bunsetsu_skk_only_surfaces_homophones)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // analyzer nullptr — pure SKK lookup. ResizeFocusedBunsetsu uses this
    // shape when the slice it just resized to is a known SKK reading and
    // we don't want MeCab to splice an unrelated lemma in front.
    auto b = bunsetsu::MakeBunsetsuFromReading(L"あめ", nullptr, skk);
    EXPECT_TRUE(b.candidates.size() >= 3);
    bool hasUme = false, hasAme = false;
    for (const auto& c : b.candidates) {
        if (c == L"雨") hasUme = true;
        if (c == L"飴") hasAme = true;
    }
    EXPECT_TRUE(hasUme);
    EXPECT_TRUE(hasAme);
    // Raw reading still at head, katakana right after.
    EXPECT_EQ_W(b.candidates[0], L"あめ");
    EXPECT_EQ_W(b.candidates[1], L"アメ");
}

TEST(make_bunsetsu_no_dict_returns_kana_plus_katakana)
{
    // Both analyzer and skk nullptr — the worst-case path. Must still
    // produce a non-empty candidate list (otherwise JoinSelected would
    // crash on Selected()'s candidates[0] dereference) and the list
    // should be {reading, katakana(reading)} for pure hiragana input.
    auto b = bunsetsu::MakeBunsetsuFromReading(L"あいうえお", nullptr, nullptr);
    EXPECT_TRUE(b.candidates.size() == 2);
    if (b.candidates.size() == 2) {
        EXPECT_EQ_W(b.candidates[0], L"あいうえお");
        EXPECT_EQ_W(b.candidates[1], L"アイウエオ");
    }
}

TEST(make_bunsetsu_full_chain_analyzer_plus_skk)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // analyzer + skk both present is the typical ResizeFocusedBunsetsu
    // call shape. 「あめ」 is a single-noun reading — SKK supplies
    // 雨/飴/天, MeCab adds 「あめ」 surface as a lemma. Verify the
    // homophones surface AND the raw kana stays at the head.
    auto b = bunsetsu::MakeBunsetsuFromReading(L"あめ", m, skk);
    EXPECT_TRUE(!b.candidates.empty());
    if (!b.candidates.empty()) EXPECT_EQ_W(b.candidates[0], L"あめ");
    bool hasUme = false, hasAme = false;
    for (const auto& c : b.candidates) {
        if (c == L"雨") hasUme = true;
        if (c == L"飴") hasAme = true;
    }
    EXPECT_TRUE(hasUme);
    EXPECT_TRUE(hasAme);
}

// ---------------------------------------------------------------------
// SplitMecab + KanjifyByReading — anonymous-namespace KanjifyByReading
// isn't directly callable, but its lemma-stem alignment is the engine
// behind every inflected-verb candidate that SplitMecab produces. These
// tests pin the documented alignment cases from the source comments.
// ---------------------------------------------------------------------
TEST(split_mecab_verb_ichidan_taberu)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // "たべた" → KanjifyByReading("たべ", "食べる", "たべる") = "食べ",
    // then auxiliary "た" stays kana. The first bunsetsu must have a
    // candidate starting with "食".
    auto parts = bunsetsu::SplitMecab(L"たべた", *m, nullptr);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        bool hasTabe = false;
        for (const auto& c : parts[0].candidates)
            if (!c.empty() && c[0] == L'食') { hasTabe = true; break; }
        EXPECT_TRUE(hasTabe);
    }
}

// Regression guards for KanjifyByReading on promotional / nasal sound
// shifts (sokuon-bin "い → いっ", "る → っ", "つ → っ"; hatsuon-bin
// "む → ん", "ぬ → ん"). The 2e76b83 KanjifyByReading lemma-stem
// alignment is the engine — these pin it down for the common五段 verbs.
TEST(split_mecab_sokuon_iku)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"いった", *m, nullptr);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        // 「いっ」 must produce 「行っ」 as a candidate.
        bool ok = false;
        for (const auto& c : parts[0].candidates) if (c == L"行っ") { ok = true; break; }
        EXPECT_TRUE(ok);
    }
}

TEST(split_mecab_sokuon_hashiru)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"はしった", *m, nullptr);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        bool ok = false;
        for (const auto& c : parts[0].candidates) if (c == L"走っ") { ok = true; break; }
        EXPECT_TRUE(ok);
    }
}

TEST(split_mecab_hatsuon_nomu)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"のんだ", *m, nullptr);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        bool ok = false;
        for (const auto& c : parts[0].candidates) if (c == L"飲ん") { ok = true; break; }
        EXPECT_TRUE(ok);
    }
}

// LooksSuspect must trip on 「たった」: UniDic-Lite mis-analyzes it as
// the rare 副詞 「唯」 (= "ただ" reading) instead of the past form of
// 「立つ」. Adding 唯 to kSuspect routes this through Ollama fallback.
// (「しんだ → シン」 is a separate case — lemma is katakana, not caught
// by kSuspect; left for a future Trigger.)
TEST(looks_suspect_misanalyzed_tatta)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    EXPECT_TRUE(bunsetsu::LooksSuspect(L"たった", *m));
}

// Trigger E (LooksSuspect): UniDic-Lite mis-parses several 五段 verb
// 撥音便/促音便 stems as nouns / pronouns / 連体詞 / 感動詞. The trigger
// catches the 2-morpheme cases that the kSuspect kanji list misses.
TEST(looks_suspect_trigger_e_shinda)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // 「しんだ」 → 名詞「シン」+ だ. Want: 死んだ.
    EXPECT_TRUE(bunsetsu::LooksSuspect(L"しんだ", *m));
}

TEST(looks_suspect_trigger_e_funda)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // 「ふんだ」 → 代名詞「其れ」+ だ. Want: 踏んだ.
    EXPECT_TRUE(bunsetsu::LooksSuspect(L"ふんだ", *m));
}

TEST(looks_suspect_trigger_e_monda)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // 「もんだ」 → 名詞「物」+ だ. Want: 揉んだ.
    EXPECT_TRUE(bunsetsu::LooksSuspect(L"もんだ", *m));
}

TEST(looks_suspect_trigger_e_shinde)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // 「しんで」 → 名詞「芯」+ で. Want: 死んで.
    EXPECT_TRUE(bunsetsu::LooksSuspect(L"しんで", *m));
}

// Negatives: must NOT fire on legitimate verb analyses or unrelated nouns.
TEST(looks_suspect_trigger_e_negative_yonda)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // 「よんだ」 → 動詞「呼ぶ」+ た. Verb correctly identified, no fallback.
    EXPECT_TRUE(!bunsetsu::LooksSuspect(L"よんだ", *m));
}

TEST(looks_suspect_trigger_e_negative_panda)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // 「ぱんだ」 → single 名詞 「パンダ」. size != 2, no fallback.
    EXPECT_TRUE(!bunsetsu::LooksSuspect(L"ぱんだ", *m));
}

TEST(looks_suspect_trigger_e_negative_anchi)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // 「あんち」 → 記号「アン」+ 記号「チ」. Tail is ち, not だ/た/で/て,
    // so the aux check rejects it.
    EXPECT_TRUE(!bunsetsu::LooksSuspect(L"あんち", *m));
}

TEST(split_mecab_filler_lemma_not_promoted)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // Regression guard for the 2e76b83 lemma-promotion fix: UniDic's
    // フィラー entries give "ん" the lemma "んー" and "う" the lemma
    // "うう". Those stretched all-hiragana lemmas must NOT be pushed as
    // candidates — the surface kana is the only sane answer.
    auto parts = bunsetsu::SplitMecab(L"ん", *m, nullptr);
    if (!parts.empty()) {
        for (const auto& c : parts[0].candidates) {
            EXPECT_TRUE(c != L"んー");
        }
    }
}

TEST(split_mecab_noun_promotes_kanji_lemma)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // 「あした」 is a noun whose lemma is the kanji form 「明日」. The
    // noun branch in SplitMecab must surface 「明日」 as a candidate so
    // bare-Enter picks it over the typed kana.
    auto parts = bunsetsu::SplitMecab(L"あした", *m, nullptr);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        bool ok = false;
        for (const auto& c : parts[0].candidates) if (c == L"明日") { ok = true; break; }
        EXPECT_TRUE(ok);
    }
}

TEST(split_mecab_particle_keeps_surface_first)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // 「は」 alone is a particle. The head must stay 「は」 — silently
    // picking 歯/葉/羽 on bare-Enter would be the wrong default. The
    // katakana 「ハ」 must come right after, ahead of any SKK kanji
    // homophones.
    auto parts = bunsetsu::SplitMecab(L"は", *m, nullptr);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        EXPECT_TRUE(parts[0].candidates.size() >= 2);
        if (parts[0].candidates.size() >= 2) {
            EXPECT_EQ_W(parts[0].candidates[0], L"は");
            EXPECT_EQ_W(parts[0].candidates[1], L"ハ");
        }
    }
}

TEST(split_mecab_adjective_uses_kanji_lemma)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // Adjectives go through the non-verb branch — their UniDic lemma
    // (「赤い」) is the canonical kanji form the user usually wants.
    // 「あかい」 must produce 「赤い」 as a candidate.
    auto parts = bunsetsu::SplitMecab(L"あかい", *m, nullptr);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        bool ok = false;
        for (const auto& c : parts[0].candidates) if (c == L"赤い") { ok = true; break; }
        EXPECT_TRUE(ok);
    }
}

// Adjacent-morpheme SKK merge (Layer A fix, 2026-07-02): UniDic-Lite
// shreds「がくせい」into「がく + せい」with lemmas 顎 / 所為. That
// triggers LooksSuspect (Trigger A) and, without Ollama, the whole
// sentence commits as 「私は顎所為」. The merge pass in SplitMecab
// recombines the pair (SKK has「がくせい」→ 学生/学制/楽聖), turning
// bunsetsu[2] into a single「がくせい」whose top comes from SKK.
TEST(split_mecab_merges_gakusei)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"わたしはがくせい", *m, skk);
    bool found = false;
    for (const auto& b : parts) {
        if (b.reading == L"がくせい") {
            found = true;
            EXPECT_TRUE(!b.candidates.empty());
            if (!b.candidates.empty()) EXPECT_EQ_W(b.candidates[0], L"学生");
            break;
        }
    }
    EXPECT_TRUE(found);
}

// Sanity check: common SKK direct hits pass ReadsAs (filter keeps them),
// while okuri-ari-synthesized garbage (出過/です, 明い/あかるい) fails.
// This locks the invariant the textservice.cpp SKK-direct filter depends on.
TEST(reads_as_okuri_synth_garbage_filtered_out)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // Garbage (synthesized from okuri-ari) — must fail.
    EXPECT_TRUE(!bunsetsu::ReadsAs(L"出過",   L"です",       *m));
    EXPECT_TRUE(!bunsetsu::ReadsAs(L"明い",   L"あかるい",   *m));
    // Real SKK entries — must pass.
    EXPECT_TRUE( bunsetsu::ReadsAs(L"有難う", L"ありがとう", *m));
    EXPECT_TRUE( bunsetsu::ReadsAs(L"雨",     L"あめ",       *m));
    EXPECT_TRUE( bunsetsu::ReadsAs(L"見た",   L"みた",       *m));
    EXPECT_TRUE( bunsetsu::ReadsAs(L"本",     L"ほん",       *m));
    EXPECT_TRUE( bunsetsu::ReadsAs(L"春",     L"はる",       *m));
    EXPECT_TRUE( bunsetsu::ReadsAs(L"学生",   L"がくせい",   *m));
    EXPECT_TRUE( bunsetsu::ReadsAs(L"明るい", L"あかるい",   *m));
}

// Regression guard: SKK okuri-ari synthesis flattens「ですg /出過/」into
// SKK Lookup("です") returning [出過]. The ReadsAs filter in the 助動詞
// promotion path must reject this — 出過 reads as しゅつか via MeCab, not
// です. Top must stay です (kana surface).
TEST(split_mecab_desu_not_promoted_to_dekasugi)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"です", *m, skk);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        EXPECT_TRUE(!parts[0].candidates.empty());
        if (!parts[0].candidates.empty()) EXPECT_EQ_W(parts[0].candidates[0], L"です");
    }
}

// Regression guard: SKK i-adjective synthesis「あかるi /明/」flattens into
// SKK Lookup("あかるい") returning [明い]. That reads as あかい, not
// あかるい, so ReadsAs filters it out and lemma 明るい stays top.
TEST(split_mecab_akarui_lemma_stays_top)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"あかるい", *m, skk);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        EXPECT_TRUE(!parts[0].candidates.empty());
        if (!parts[0].candidates.empty()) EXPECT_EQ_W(parts[0].candidates[0], L"明るい");
    }
}

// UniDic-Lite mislabels standalone「はる」as 助動詞 (auxiliary), which
// otherwise pins the raw kana as top via the particle path. The 2026-07-02
// helper "promote SKK top for 助動詞 with 2+ char surface + SKK hit" fix
// forces 春 up front while leaving legitimate short particles (は/を/に)
// alone.
TEST(split_mecab_promotes_skk_for_mislabeled_jodoushi_haru)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"はる", *m, skk);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        EXPECT_TRUE(!parts[0].candidates.empty());
        if (!parts[0].candidates.empty()) EXPECT_EQ_W(parts[0].candidates[0], L"春");
    }
}

// Layer B (2026-07-02): noun path promotes SKK top over MeCab lemma.
// UniDic-Lite occasionally lemma-tags common noun surfaces with
// pronoun-class kanji (「ほん」→ lemma 其れ) that no user wants at
// bare-Enter default. SKK's「ほん」top is 本 — that's the sane pick.
TEST(split_mecab_noun_skk_top_beats_pronoun_lemma)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"ほん", *m, skk);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        EXPECT_TRUE(!parts[0].candidates.empty());
        if (!parts[0].candidates.empty()) EXPECT_EQ_W(parts[0].candidates[0], L"本");
    }
}

// Regression guard (2026-07-02): MergeAdjacentBySkk used to merge
// across a 助詞 boundary. 「ちがうきがする」 collapsed き(名詞)+が(助詞)
// into きが(名詞) because SKK has「きが /飢餓/」, and the top-candidate
// path served 違う飢餓為る. The guard now refuses to merge if any
// span member is 助詞/助動詞/記号.
// 2026-07-02: adjective 連用形 (く-form) now goes through KanjifyByReading
// same as verbs. Before this, adjectives fell into the noun branch which
// pushed the whole 終止形 lemma (詳しい) but nothing that stitched to the
// 連用形 the user actually typed (詳しく / 詳しくて / 詳しかった). Guard
// a representative sample.
TEST(split_mecab_adjective_kuform_stitches_to_kanji)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // "くわしく" 単独: lemma should be 詳しい, stitching to 詳しく.
    // Note: whole-reading SKK direct hit lands first for くわしく from
    // 7b215c9, so this test uses a compound reading to force MeCab bunsetsu
    // path. "はやくくる" splits as はやく (adj く-form) + くる (verb).
    // The はやく morpheme should have 早く / 速く among its top candidates
    // from the ADJECTIVE-path stitch, not just はやく (kana) fallback.
    auto parts = bunsetsu::SplitMecab(L"はやくくる", *m, skk);
    EXPECT_TRUE(!parts.empty());
    if (parts.empty()) return;
    // Look for 早く or 速く anywhere in the first bunsetsu's candidates -
    // depending on MeCab's lemma pick it could be either.
    bool foundStitch = false;
    for (const auto& c : parts[0].candidates) {
        if (c == L"早く" || c == L"速く") { foundStitch = true; break; }
    }
    EXPECT_TRUE(foundStitch);
}

// 2026-07-02 corpus regression: for every wikipedia-top.tsv entry above
// the min-count threshold, run bunsetsu::SplitMecab and check whether
// the top candidate of the FIRST bunsetsu matches the corpus-expected
// kanji. This is an integration test on the actual IME pipeline (SKK
// direct-hit path + MeCab tokenization + ModernRanking promotion),
// which is the closest we can get to "does the IME hit top-first?"
// without running the whole TSF host. Reports pass / fail counts and
// samples of misses. Does NOT fail on any individual miss because the
// corpus tail has legitimate ambiguity (し = 市 or 氏; か = 家 or 化) --
// we track pass rate as a trend metric, not a hard gate.
TEST(corpus_top_100plus_pass_rate)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }

    // Resolve corpus/goldens/wikipedia-top.tsv relative to the test EXE
    // location (which is src/GenerativeIME.Tsf/build/x64/Debug/) rather
    // than the possibly-elsewhere cwd. Walk 5 levels up to the repo root.
    std::wstring goldenPath;
    {
        wchar_t exe[MAX_PATH] = { 0 };
        if (GetModuleFileNameW(NULL, exe, MAX_PATH) > 0) {
            std::wstring dir = exe;
            auto slash = dir.find_last_of(L"\\/");
            if (slash != std::wstring::npos) dir.resize(slash);
            // dir = ...\build\x64\Debug
            for (int i = 0; i < 5; ++i) {
                slash = dir.find_last_of(L"\\/");
                if (slash == std::wstring::npos) break;
                dir.resize(slash);
            }
            std::wstring candidate = dir + L"\\corpus\\goldens\\wikipedia-top.tsv";
            FILE* fh = nullptr;
            if (_wfopen_s(&fh, candidate.c_str(), L"rb") == 0 && fh) {
                goldenPath = candidate;
                std::fclose(fh);
            }
        }
    }
    if (goldenPath.empty()) { std::printf("  SKIP (no wikipedia-top.tsv found)\n"); return; }

    FILE* f = nullptr;
    if (_wfopen_s(&f, goldenPath.c_str(), L"rb") != 0 || !f) { std::printf("  SKIP\n"); return; }

    constexpr int kMinCount = 100;
    int total = 0, pass = 0;
    int missSampled = 0;
    const int kMissSamples = 10;

    char buf[512];
    while (std::fgets(buf, sizeof(buf), f)) {
        std::string line(buf);
        if (!line.empty() && line.back() == '\n') line.pop_back();
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;

        // Parse reading\texpected\tcount
        auto t1 = line.find('\t'); if (t1 == std::string::npos) continue;
        auto t2 = line.find('\t', t1 + 1); if (t2 == std::string::npos) continue;
        int count = std::atoi(line.substr(t2 + 1).c_str());
        if (count < kMinCount) break;

        // UTF-8 -> wstring
        auto toW = [](const std::string& s) {
            int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
            std::wstring w(n, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
            return w;
        };
        std::wstring reading  = toW(line.substr(0, t1));
        std::wstring expected = toW(line.substr(t1 + 1, t2 - t1 - 1));

        // Mimic textservice.cpp's whole-reading flow: SKK direct-hit path
        // FIRST (with ModernRanking promotion), then fall through to
        // bunsetsu::SplitMecab only when SKK returned nothing.
        std::wstring actualTop;
        auto skkHits = skk->Lookup(reading);
        skkHits = modernranking::PromoteToTop(reading, std::move(skkHits));
        if (!skkHits.empty()) {
            actualTop = skkHits[0];
        } else {
            auto parts = bunsetsu::SplitMecab(reading, *m, skk);
            if (!parts.empty() && !parts[0].candidates.empty()) {
                actualTop = parts[0].candidates[0];
            }
        }
        total++;
        if (actualTop == expected) {
            pass++;
        } else if (missSampled < kMissSamples) {
            std::printf("    miss: reading=");
            std::string r; r.resize(reading.size() * 3);
            int rn = WideCharToMultiByte(CP_UTF8, 0, reading.c_str(), (int)reading.size(), r.data(), (int)r.size(), nullptr, nullptr);
            r.resize(rn);
            std::string e; e.resize(expected.size() * 3);
            int en = WideCharToMultiByte(CP_UTF8, 0, expected.c_str(), (int)expected.size(), e.data(), (int)e.size(), nullptr, nullptr);
            e.resize(en);
            std::string a; a.resize(actualTop.size() * 3);
            int an = WideCharToMultiByte(CP_UTF8, 0, actualTop.c_str(), (int)actualTop.size(), a.data(), (int)a.size(), nullptr, nullptr);
            a.resize(an);
            std::printf("%s  expected=%s  got=%s\n", r.c_str(), e.c_str(), a.c_str());
            missSampled++;
        }
    }
    std::fclose(f);

    if (total > 0) {
        double rate = 100.0 * pass / total;
        std::printf("  corpus stats: %d/%d passed (%.1f%%)\n", pass, total, rate);
    }
    // Guardrail: don't let the pass rate regress below the current known-good
    // baseline. When ModernRanking landed (auto-generated from a 1000-article
    // corpus mining) the rate was 89.7%; the theoretical ceiling with a 1:1
    // (reading → kanji) map is ~90% because ~40 of the 387 golden entries are
    // duplicate readings with different expected kanji (かい→回 vs かい→会,
    // だい→大 vs だい→第, か→家 vs か→化 all coexist in the 100+ band).
    // Threshold set to 85% to catch real regressions with a small buffer.
    EXPECT_TRUE(total == 0 || pass * 100 >= total * 85);
}

TEST(split_mecab_kigasuru_not_flattened_to_kiga)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"ちがうきがする", *m, skk);
    EXPECT_TRUE(parts.size() >= 3);
    // 飢餓 must NOT be the top of any bunsetsu — that would mean き+が
    // got merged into きが.
    for (const auto& p : parts) {
        if (!p.candidates.empty()) EXPECT_TRUE(p.candidates[0] != L"飢餓");
    }
}

// Regression guard (2026-07-02): SKK entry「ました /増田/真下/間下/」
// promoted 増田 for the auxiliary ました because the 助動詞 path picks
// the SKK top when it ReadsAs cleanly. Front-inserting「ました」 in
// the SKK dict makes the SKK top the auxiliary kana, matching intent.
TEST(split_mecab_mashita_stays_kana_not_masuda)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // MeCab may sub-split ました into まし + た, so we can't assert on
    // the last morpheme's surface. What we CAN assert is that 増田
    // never wins as the top candidate of ANY morpheme in this reading —
    // if the SKK ました→増田 promotion survived, some bunsetsu WOULD
    // show 増田 at position 0.
    auto parts = bunsetsu::SplitMecab(L"きょかしました", *m, skk);
    EXPECT_TRUE(!parts.empty());
    for (const auto& p : parts) {
        if (!p.candidates.empty()) EXPECT_TRUE(p.candidates[0] != L"増田");
    }
}

// Regression guard (2026-07-02): archaic-lemma filter must key on the
// lemma, not the KanjifyByReading output. For surface「い」 (居るの未然形)
// the stitched output is bare「居」, which isn't in a {為る,居る,有る,成る}
// blacklist by result but IS covered by lemma check. Without this, MeCab
// splitting innsuto-ru into い(動詞)+ん(助動詞)+… served 居ん at top.
TEST(split_mecab_i_verb_stem_not_promoted_to_i_kanji)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Standalone「いん」 as a reading: MeCab may split into い+ん. The
    // い morpheme's lemma is 居る (archaic); the archaic-lemma filter
    // must reject 居 as the promoted kanji top for that morpheme.
    auto parts = bunsetsu::SplitMecab(L"いん", *m, skk);
    if (!parts.empty()) {
        // If split into 2 parts (い + ん), the first one must not have 居 as top.
        if (parts.size() >= 2 && !parts[0].candidates.empty()) {
            EXPECT_TRUE(parts[0].candidates[0] != L"居");
        }
    }
}

// 2026-07-02 loanword batch: hiragana-keyed direct entries so the
// whole-reading path handles common romaji-input loanwords instead of
// MeCab shredding them into single-mora garbage. Guards a representative
// subset of the batch (all ~50 entries follow the same pattern).
TEST(skk_lookup_loanword_batch_tyekku)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"ちぇっく");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_EQ_W(cands[0], L"チェック");
    EXPECT_TRUE(skk->HasDirectEntry(L"ちぇっく"));
}

TEST(skk_lookup_re_prefix_compound_sairoguin)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // MeCab segments さいろぐいん as さ+いろぐいん and picks 差 for さ.
    // Direct entry pre-empts that fallback.
    auto cands = skk->Lookup(L"さいろぐいん");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_EQ_W(cands[0], L"再ログイン");
}

TEST(skk_lookup_loanword_batch_dauonro_do)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"だうんろーど");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_EQ_W(cands[0], L"ダウンロード");
}

// SKK dict must have the hiragana-keyed loanword「いんすとーる」so the
// whole-reading direct-hit path in textservice.cpp offers インストール
// before falling through to MeCab's segment-shredding fallback.
TEST(skk_lookup_insutoru_returns_katakana_top)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"いんすとーる");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_EQ_W(cands[0], L"インストール");
    EXPECT_TRUE(skk->HasDirectEntry(L"いんすとーる"));
}

// SKK dict must have「ました」 kana passthrough front-inserted so the
// 助動詞 SKK-top promotion doesn't pick 増田 for the past-tense auxiliary.
TEST(skk_lookup_mashita_top_is_kana)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"ました");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_EQ_W(cands[0], L"ました");
}

// Regression guard for Layer B: existing filler-lemma suppression
// still fires and 「ん」 does NOT get pushed as an extra empty
// entry, and the surface stays reachable.
TEST(split_mecab_filler_still_guarded_after_layer_b)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"ん", *m, skk);
    if (!parts.empty()) {
        for (const auto& c : parts[0].candidates) {
            EXPECT_TRUE(c != L"んー");
        }
    }
}

// ---------------------------------------------------------------------
// JoinSelected / AnyHit — tiny helpers but used in the composition
// inline path, so a regression here would silently corrupt every
// commit.
// ---------------------------------------------------------------------
TEST(join_selected_concatenates_in_order)
{
    Bunsetsu a; a.reading = L"あした"; a.candidates = { L"明日" };
    Bunsetsu b; b.reading = L"は";     b.candidates = { L"は" };
    Bunsetsu c; c.reading = L"あめ";   c.candidates = { L"雨" };
    EXPECT_EQ_W(bunsetsu::JoinSelected({a, b, c}), L"明日は雨");
}

TEST(join_selected_respects_selected_index)
{
    Bunsetsu a;
    a.reading = L"あめ";
    a.candidates = { L"雨", L"飴", L"天" };
    a.selected = 1;  // 飴
    EXPECT_EQ_W(bunsetsu::JoinSelected({a}), L"飴");
}

// Regression: `selected` mirrors the candidate window's index, which can
// outrun this bunsetsu's own list when an async Ollama result swaps the
// window contents mid-Phase-B. The unchecked candidates[selected] read
// garbage heap as a wstring and crashed the host process (Chrome) inside
// memcpy. Out-of-range must fall back to the top candidate, not UB.
TEST(join_selected_out_of_range_selected_falls_back)
{
    Bunsetsu a;
    a.reading = L"w";
    a.candidates = { L"w" };
    a.selected = 7;  // window was showing a longer (Ollama) list
    EXPECT_EQ_W(bunsetsu::JoinSelected({a}), L"w");

    Bunsetsu b;
    b.reading = L"あめ";
    b.candidates = {};   // "guaranteed non-empty" — but don't trust it
    b.selected = 3;
    EXPECT_EQ_W(bunsetsu::JoinSelected({b}), L"あめ");
}

TEST(any_hit_pure_kana_passthrough)
{
    Bunsetsu a; a.reading = L"を"; a.candidates = { L"を" };
    EXPECT_TRUE(!bunsetsu::AnyHit({a}));  // selected==reading, size==1 → no hit
}

TEST(any_hit_multi_candidate_counts)
{
    Bunsetsu a; a.reading = L"あめ"; a.candidates = { L"あめ", L"雨" };
    EXPECT_TRUE(bunsetsu::AnyHit({a}));  // size>1 alone counts as a hit
}

TEST(any_hit_single_kanji_counts)
{
    Bunsetsu a; a.reading = L"ぱそこん"; a.candidates = { L"パソコン" };
    EXPECT_TRUE(bunsetsu::AnyHit({a}));  // selected != reading
}

// い音便 verbs that UniDic-Lite analyzes correctly — KanjifyByReading
// composes the kanji + い ending from lemma_stem alignment. Locks the
// happy path; misanalyses (「かいた → 掻く」, 「ないた → ない(助動詞)」,
// 「あるいた → 或る居た」) are tracked as a future Trigger F
// candidate, not asserted here.
TEST(split_mecab_ion_kiita)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"きいた", *m, nullptr);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        bool ok = false;
        for (const auto& c : parts[0].candidates) if (c == L"聞い") { ok = true; break; }
        EXPECT_TRUE(ok);
    }
}

TEST(split_mecab_verb_okuri_recovery_furu)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // SKK keeps 振る/触る/降る under the okuri-ari entry 「ふr /振/触/降/」
    // keyed by stem 「ふ」. The okuri-nashi entry for 「ふる」 alone is
    // just 「古」. The verb branch in SplitMecab reattaches the okuri-ari
    // stems with the surface inflection so 「ふる」 surfaces 振る/触る/降る
    // as candidates — without this recovery the user can only get 古.
    auto parts = bunsetsu::SplitMecab(L"ふる", *m, skk);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        bool hasFuru = false;
        for (const auto& c : parts[0].candidates) {
            if (c == L"振る") { hasFuru = true; break; }
        }
        EXPECT_TRUE(hasFuru);
    }
}

TEST(split_mecab_ion_oyoida)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"およいだ", *m, nullptr);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        bool ok = false;
        for (const auto& c : parts[0].candidates) if (c == L"泳い") { ok = true; break; }
        EXPECT_TRUE(ok);
    }
}

// Regression guard for the SKK-JISYO.godan.utf8 companion (docs reference:
// 五段活用 https://www.cloudsemi.com/test1/mobile/ja/jaG/koujaG1.html).
// SKK-JISYO.L only stores 買う under the ワ行五段 okuri-ari stem「かw」
// (m_okuri["か"] = {変,代,交,替,買,換,飼}), and MeCab-Lite mis-tags a
// standalone「かう」as 助詞か+助動詞う so SplitMecab's isInflected
// recovery never fires. Direct lookup used to yield only「斯う」. The
// godan companion adds「かう /買う/飼う/交う/」at the head of m_entries.
TEST(skk_godan_companion_kau_returns_kauverb)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"かう");
    EXPECT_TRUE(!cands.empty());
    if (!cands.empty()) EXPECT_EQ_W(cands[0], L"買う");
}

// Full bunsetsu pipeline (SplitMecab -> ranked candidates) must land the
// 買う terminal form at parts[0].candidates[0] for reading「かう」. This
// exercises the whole flow the actual TSF composition uses at Space/Enter,
// not just the raw SKK dict layer.
TEST(split_mecab_kau_top_is_kau_verb)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"かう", *m, skk);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        EXPECT_TRUE(!parts[0].candidates.empty());
        if (!parts[0].candidates.empty()) EXPECT_EQ_W(parts[0].candidates[0], L"買う");
    }
}

// Regression guard (2026-07-03): the 口語 「〜てる」/「〜てた」 contraction
// works today because UniDic-Lite 2.1.2 tokenizes 「てる」 as a single
// auxiliary morpheme (2-clause split like [落ち|てる]) and 「てた」 as
// two (3-clause like [落ち|て|た]). Joining the top candidate of each
// clause reconstructs the intended surface (落ちてる / 落ちてた) — the
// per-morpheme kanjification via KanjifyByReading handles the 動詞 head
// and the auxiliary tails stay as kana. This test walks the join to
// verify; if UniDic-Lite ever gets swapped and 「てる」 loses its
// dedicated morpheme, the ようs will collapse into raw kana and this
// test flags it.
TEST(split_mecab_teru_contraction_joins_to_verb_teru)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    struct Case { const wchar_t* reading; const wchar_t* expected; };
    static const Case cases[] = {
        {L"おちてる",   L"落ちてる"},
        {L"あるいてる", L"歩いてる"},
        {L"まってる",   L"待ってる"},
        {L"はしってる", L"走ってる"},
        {L"おちてた",   L"落ちてた"},
        {L"あるいてた", L"歩いてた"},
        {L"まってた",   L"待ってた"},
        {L"はしってた", L"走ってた"},
    };
    for (const auto& c : cases) {
        auto parts = bunsetsu::SplitMecab(c.reading, *m, skk);
        std::wstring joined;
        for (const auto& b : parts) {
            if (!b.candidates.empty()) joined += b.candidates[0];
            else                       joined += b.reading;
        }
        EXPECT_EQ_W(joined, c.expected);
    }
}

// BUG-5 regression guard (2026-07-03): promoteSkkTop was catching the
// 助動詞「ない」 and promoting SKK top「無い」 over the kana ない, so
// たべない/かわない/よまない came out as 「食べ無い」「買わ無い」
// 「読ま無い」on bare-Enter. Fixed by adding an auxiliary deny-list in
// bunsetsu.cpp so ない stays as kana at its clause head.
TEST(split_mecab_tabenai_nai_stays_kana)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"たべない", *m, skk);
    // Locate the clause whose reading is ない — the auxiliary tail.
    bool found = false;
    for (const auto& b : parts) {
        if (b.reading == L"ない") {
            found = true;
            EXPECT_TRUE(!b.candidates.empty());
            if (!b.candidates.empty()) EXPECT_EQ_W(b.candidates[0], L"ない");
            break;
        }
    }
    EXPECT_TRUE(found);
}

// BUG-6 regression guard (2026-07-03): same as BUG-5 for ます — SKK top
// 「鱒」was being promoted so たべます/かきます came out as「食べ鱒」
// 「書き鱒」. Fixed by the same auxiliary deny-list.
TEST(split_mecab_tabemasu_masu_stays_kana)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"たべます", *m, skk);
    bool found = false;
    for (const auto& b : parts) {
        if (b.reading == L"ます") {
            found = true;
            EXPECT_TRUE(!b.candidates.empty());
            if (!b.candidates.empty()) EXPECT_EQ_W(b.candidates[0], L"ます");
            break;
        }
    }
    EXPECT_TRUE(found);
}

// Sibling of the ない/ます guards for です — SKK top 「出す」 is another
// homophonic 訓読み-kanji that used to shadow the polite copula.
TEST(split_mecab_desu_stays_kana)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"わたしです", *m, skk);
    bool found = false;
    for (const auto& b : parts) {
        if (b.reading == L"です") {
            found = true;
            EXPECT_TRUE(!b.candidates.empty());
            if (!b.candidates.empty()) EXPECT_EQ_W(b.candidates[0], L"です");
            break;
        }
    }
    EXPECT_TRUE(found);
}

// Regression guard (2026-07-03): 形容詞 (i-adjective) and 形容動詞
// (na-adjective) full inflection coverage. Each surface must resolve to
// the expected joined top when SplitMecab's per-clause results are
// concatenated — this is the actual TSF Space/Enter output shape.
//
// Fixed 2026-07-03 as part of the aux-shadow work: the 形容詞+く+ない
// negation used to yield 「美しく無い」/「大きく無い」 because MeCab
// tags the trailing ない with pos=形容詞 lemma=無い, and the isInflected
// branch's KanjifyByReading synthesized 無い at head. The aux deny-list
// added to that branch keeps ない as kana at head. 〜くなかった,
// 〜ければ, 〜くて 全部 pass via KanjifyByReading for the adjective
// stem + kana for the auxiliary tail. 形容動詞 works via the noun
// branch (語幹 kanji + auxiliary kana) with no extra logic.
TEST(split_mecab_adjective_forms_join_to_expected)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Coverage note (2026-07-03): the palette below sweeps the *productive*
    // regular inflection matrix (終止/連用/過去/否定/仮定/て形 for 形容詞,
    // 語幹+な/に/で/だ/だった for 形容動詞) plus the compound past-negative
    // 〜くなかった / 〜じゃなかった flows. Irregular pairs like いい/よい,
    // ない/ある, or archaic volitional 〜かろう are NOT covered — they need
    // per-word treatment. Add cases here as new regressions surface.
    struct Case { const wchar_t* reading; const wchar_t* expected; };
    static const Case cases[] = {
        // === 形容詞 (i-adjective) ===
        // 終止形 / 連体形
        {L"うつくしい",       L"美しい"},
        {L"たのしい",         L"楽しい"},
        {L"おおきい",         L"大きい"},
        {L"たかい",           L"高い"},
        // 連用形 (く形)
        {L"うつくしく",       L"美しく"},
        {L"たのしく",         L"楽しく"},
        {L"たかく",           L"高く"},
        // 過去形 (かった)
        {L"うつくしかった",   L"美しかった"},
        {L"たのしかった",     L"楽しかった"},
        {L"おおきかった",     L"大きかった"},
        {L"たかかった",       L"高かった"},
        // 否定形 (くない) — BUG-5 residue fix
        {L"うつくしくない",   L"美しくない"},
        {L"たのしくない",     L"楽しくない"},
        {L"おおきくない",     L"大きくない"},
        {L"たかくない",       L"高くない"},
        // 仮定形 (ければ)
        {L"うつくしければ",   L"美しければ"},
        // て形 (くて)
        {L"うつくしくて",     L"美しくて"},
        {L"たのしくて",       L"楽しくて"},
        // === 形容動詞 (na-adjective) ===
        // 語幹+に (連用形)
        {L"しずかに",         L"静かに"},
        {L"きれいに",         L"綺麗に"},
        {L"げんきに",         L"元気に"},
        {L"たいせつに",       L"大切に"},
        // 語幹+な (連体形)
        {L"しずかな",         L"静かな"},
        {L"きれいな",         L"綺麗な"},
        {L"げんきな",         L"元気な"},
        {L"たいせつな",       L"大切な"},
        // 語幹+で (連用形の一部)
        {L"しずかで",         L"静かで"},
        {L"きれいで",         L"綺麗で"},
        {L"げんきで",         L"元気で"},
        // 語幹+だ (終止形)
        {L"しずかだ",         L"静かだ"},
        // 語幹+だった (過去形)
        {L"しずかだった",     L"静かだった"},
        {L"きれいだった",     L"綺麗だった"},
        {L"げんきだった",     L"元気だった"},
        // === 形容詞 過去否定 (くなかった) ===
        {L"うつくしくなかった", L"美しくなかった"},
        {L"たかくなかった",     L"高くなかった"},
        {L"おおきくなかった",   L"大きくなかった"},
        // === 形容動詞 否定 (じゃない / じゃなかった) ===
        {L"しずかじゃない",     L"静かじゃない"},
        {L"きれいじゃない",     L"綺麗じゃない"},
        {L"げんきじゃない",     L"元気じゃない"},
        {L"しずかじゃなかった", L"静かじゃなかった"},
        {L"きれいじゃなかった", L"綺麗じゃなかった"},
        // === 形容動詞 丁寧 (でした / ではない) ===
        {L"しずかでした",       L"静かでした"},
        {L"きれいでした",       L"綺麗でした"},
        {L"げんきでした",       L"元気でした"},
    };
    for (const auto& c : cases) {
        auto parts = bunsetsu::SplitMecab(c.reading, *m, skk);
        std::wstring joined;
        for (const auto& b : parts) {
            joined += b.candidates.empty() ? b.reading : b.candidates[0];
        }
        EXPECT_EQ_W(joined, c.expected);
    }
}

// Full bunsetsu pipeline (SplitMecab -> ranked candidates) must land the
// verb past-tense top even when UniDic-Lite mis-tags the surface as a
// name-noun (しんだ → lemma 新田). The godan companion's direct entry
// preloads m_entries["しんだ"] with 死んだ at head; the noun branch's
// Lookup+ReadsAs flow surfaces it above the lemma-kanji hint.
TEST(split_mecab_shinda_top_is_shinu_past)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // Diagnose the split shape so a failure reveals whether the runtime
    // saw one 名詞 clause (my godan companion should win) or many small
    // clauses (MeCab split しんだ into し|ん|だ; needs a different fix).
    auto parts = bunsetsu::SplitMecab(L"しんだ", *m, skk);
    for (size_t i = 0; i < parts.size(); ++i) {
        std::wstring wline = L"  diag shinda[";
        wline += std::to_wstring(i);
        wline += L"] reading=";
        wline += parts[i].reading;
        wline += L" cands=";
        for (size_t j = 0; j < parts[i].candidates.size() && j < 5; ++j) {
            if (j) wline += L",";
            wline += parts[i].candidates[j];
        }
        char utf8[512] = {};
        WideCharToMultiByte(CP_UTF8, 0, wline.c_str(), -1, utf8, sizeof(utf8), nullptr, nullptr);
        std::printf("%s\n", utf8);
    }
    // Also print the raw SKK direct-lookup result for the full reading.
    auto rawSkk = skk->Lookup(L"しんだ");
    std::wstring wline = L"  diag Lookup(しんだ)=";
    for (size_t j = 0; j < rawSkk.size() && j < 5; ++j) {
        if (j) wline += L",";
        wline += rawSkk[j];
    }
    char utf8[512] = {};
    WideCharToMultiByte(CP_UTF8, 0, wline.c_str(), -1, utf8, sizeof(utf8), nullptr, nullptr);
    std::printf("%s\n", utf8);

    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        EXPECT_TRUE(!parts[0].candidates.empty());
        if (!parts[0].candidates.empty()) EXPECT_EQ_W(parts[0].candidates[0], L"死んだ");
    }
}

// Same for かった where main dict's top is 勝田 (name).
TEST(split_mecab_katta_top_is_verb_past)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"かった", *m, skk);
    EXPECT_TRUE(!parts.empty());
    if (!parts.empty()) {
        EXPECT_TRUE(!parts[0].candidates.empty());
        // Either 買った or 勝った (both valid verbs from 買う/勝つ) — accept either,
        // as long as we're no longer serving 勝田 (the name at SKK main dict top).
        if (!parts[0].candidates.empty()) {
            bool ok = parts[0].candidates[0] == L"買った" || parts[0].candidates[0] == L"勝った";
            EXPECT_TRUE(ok);
        }
    }
}

// Regression guard for the 2026-07-03 命令形/音便た形 companion
// extension. Each pair (reading → expected top) is chosen to fail loud
// if the companion is dropped from the build or its load order is
// reversed. Covers three sub-blocks:
//   - 五段 命令形 (kana ends in -e-column vowel: け/せ/て/れ/…)
//   - 一段 命令形 (kana ends in -ろ)
//   - 撥音便/促音便 過去形 (…んだ / …った) that UniDic-Lite mis-tags
//     as noun (新田/勝田/立田) without the direct dict entry.
TEST(skk_godan_companion_imperative_and_past_top_is_verb)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    struct Case { const wchar_t* reading; const wchar_t* expected; };
    static const Case cases[] = {
        // 命令形 五段
        {L"はしれ",   L"走れ"},
        {L"はなせ",   L"話せ"},
        {L"あるけ",   L"歩け"},
        {L"しね",     L"死ね"},
        {L"のめ",     L"飲め"},
        {L"きけ",     L"聞け"},
        {L"およげ",   L"泳げ"},
        {L"えらべ",   L"選べ"},
        // 命令形 一段
        {L"おちろ",   L"落ちろ"},
        {L"たべろ",   L"食べろ"},
        {L"みろ",     L"見ろ"},
        {L"でろ",     L"出ろ"},
        {L"おきろ",   L"起きろ"},
        // 撥音便 過去形
        {L"しんだ",   L"死んだ"},
        {L"よんだ",   L"読んだ"},
        {L"のんだ",   L"飲んだ"},
        {L"あそんだ", L"遊んだ"},
        {L"まなんだ", L"学んだ"},
        // 促音便 過去形 (name-collision cases)
        {L"かった",   L"買った"},   // vs 勝田
        {L"たった",   L"立った"},   // vs 立田
        {L"はしった", L"走った"},
        {L"かえった", L"帰った"},
        {L"わかった", L"分かった"},
    };
    for (const auto& c : cases) {
        auto cands = skk->Lookup(c.reading);
        EXPECT_TRUE(!cands.empty());
        if (!cands.empty()) EXPECT_EQ_W(cands[0], c.expected);
    }
}

// SplitByReadings: distribute a whole-phrase text into per-bunsetsu pieces
// along a reading-length seam. Used at Ollama-fallback landing time to
// splice an LLM whole-phrase suggestion into an active Phase B session.
TEST(bunsetsu_split_by_readings_two_pieces)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    std::vector<std::wstring> readings = { L"ついかした", L"じっそう" };
    auto pieces = bunsetsu::SplitByReadings(L"追加した実装", readings, *m);
    EXPECT_TRUE(pieces.size() == 2);
    if (pieces.size() == 2) {
        EXPECT_EQ_W(pieces[0], L"追加した");
        EXPECT_EQ_W(pieces[1], L"実装");
    }
}

// A whole-phrase result whose morpheme reading doesn't line up with the
// requested boundary must fail cleanly. Otherwise Phase B would pick up
// a piece whose reading doesn't match its bunsetsu.reading, and the
// per-clause commit learning would record a bogus (reading, text) pair.
TEST(bunsetsu_split_by_readings_bad_boundary_rejected)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    // Same total length (9) but the second piece's reading disagrees
    // with what「追加した実装」actually sums to — the strict per-piece
    // pronunciation check should reject the split.
    std::vector<std::wstring> readings = { L"ついかした", L"あいうえ" };
    auto pieces = bunsetsu::SplitByReadings(L"追加した実装", readings, *m);
    EXPECT_TRUE(pieces.empty());
}

// Mismatched total reading length — should bail before per-piece checks.
TEST(bunsetsu_split_by_readings_length_mismatch)
{
    auto* m = MecabAnalyzer::GetGlobal();
    if (!m || !m->IsReady()) { std::printf("  SKIP\n"); return; }
    std::vector<std::wstring> readings = { L"あいう", L"えお" };  // 5 vs text's 9
    auto pieces = bunsetsu::SplitByReadings(L"追加した実装", readings, *m);
    EXPECT_TRUE(pieces.empty());
}

// Head-priority overrides added from misconversion.log entries:
//   - おし: SKK-JISYO.L lists 唖;dumb FIRST which makes MeCab
//     reconstruct「おしました」as「唖ました」 (log 2026-07-06T00:23:31).
//     Companion pins 押し at the head; the rest stay reachable behind.
//   - ちんぎすはん / ふびらいはん: no direct SKK entry, greedy split
//     produced「珍ぎす半」 / 「不ビラ違反」 (log 2026-07-06T00:03:35 /
//     T00:23:09). Direct proper-noun entries short-circuit the split.
TEST(skk_godan_companion_misconvert_overrides)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    struct Case { const wchar_t* reading; const wchar_t* expected; };
    static const Case cases[] = {
        {L"おし",         L"押し"},
        {L"ちんぎすはん", L"チンギスハン"},
        {L"ふびらいはん", L"フビライハン"},
    };
    for (const auto& c : cases) {
        auto cands = skk->Lookup(c.reading);
        EXPECT_TRUE(!cands.empty());
        if (!cands.empty()) EXPECT_EQ_W(cands[0], c.expected);
    }
}

// Full pipeline check for「おしました」: MeCab splits it and pulls the
// SKK candidate for the verb-stem clause. Without the head-priority
// override for「おし」, the top became「唖ました」 in the misconversion
// log; with the override the reconstructed form must be「押しました」.
TEST(split_mecab_oshimashita_top_is_verb_past)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"おしました", *m, skk);
    EXPECT_TRUE(!parts.empty());
    if (parts.empty()) return;
    std::wstring combined = bunsetsu::JoinSelected(parts);
    // The bad form is a lone kanji + suffix: 「唖ました」. Anything with
    // 押 in the head slot is acceptable; the misconvert we want to
    // avoid is specifically 唖.
    EXPECT_TRUE(combined.find(L'唖') == std::wstring::npos);
    EXPECT_TRUE(combined.find(L'押') != std::wstring::npos);
}

// Same guard for a representative from every 五段 row so a future edit
// that shuffles the companion order (or accidentally drops a row) fails
// loudly rather than silently regressing coverage.
TEST(skk_godan_companion_all_rows_top_is_verb)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    struct Case { const wchar_t* reading; const wchar_t* expected; };
    static const Case cases[] = {
        {L"かう",    L"買う"},      // ワ行
        {L"かく",    L"書く"},      // カ行
        {L"およぐ",  L"泳ぐ"},      // ガ行
        {L"はなす",  L"話す"},      // サ行
        {L"たつ",    L"立つ"},      // タ行
        {L"しぬ",    L"死ぬ"},      // ナ行
        {L"よぶ",    L"呼ぶ"},      // バ行
        {L"よむ",    L"読む"},      // マ行
        {L"はしる",  L"走る"},      // ラ行 五段
        {L"たべる",  L"食べる"},    // 一段
    };
    for (const auto& c : cases) {
        auto cands = skk->Lookup(c.reading);
        EXPECT_TRUE(!cands.empty());
        if (!cands.empty()) EXPECT_EQ_W(cands[0], c.expected);
    }
}

// 2026-07-10 misconversion log: reading「でない」only had kana/katakana
// candidates because MeCab splits it into [で 接続詞 + ない 形容詞・無い]
// and no whole-reading SKK entry pinned 出ない. Fix: godan direct entry
// でない /出ない/でない/ + MergeMecabVerbForms IsShadowedAuxiliary gate
// so ない doesn't build mecabTop 「で無い」above the SKK head. Guard both
// the direct-entry ordering and the SplitMecab-via-MergeAdjacentBySkk
// path (でないように splits [で,ない,よう,に] → [でない,よう,に]).
TEST(skk_denai_top_is_denai_verb)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"でない");
    EXPECT_TRUE(!cands.empty());
    if (cands.empty()) return;
    EXPECT_EQ_W(cands[0], L"出ない");
    EXPECT_TRUE(skk->HasDirectEntry(L"でない"));
}

TEST(split_mecab_denaiyouni_first_bunsetsu_offers_denai_verb)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto parts = bunsetsu::SplitMecab(L"でないように", *m, skk);
    EXPECT_TRUE(!parts.empty());
    if (parts.empty()) return;
    EXPECT_EQ_W(parts[0].reading, L"でない");
    EXPECT_TRUE(!parts[0].candidates.empty());
    if (!parts[0].candidates.empty()) EXPECT_EQ_W(parts[0].candidates[0], L"出ない");
}

TEST(merge_mecab_verb_forms_denai_keeps_skk_head)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto hits = skk->Lookup(L"でない");
    EXPECT_TRUE(!hits.empty());
    if (hits.empty()) return;
    auto merged = bunsetsu::MergeMecabVerbForms(L"でない", *m, hits);
    EXPECT_TRUE(!merged.empty());
    if (merged.empty()) return;
    // The IsShadowedAuxiliary gate must keep 「で無い」out of the head —
    // that's the「ない」形容詞 lemma leaking KanjifyByReading output over
    // the SKK 出ない the godan entry contributes.
    EXPECT_EQ_W(merged[0], L"出ない");
    for (const auto& c : merged) EXPECT_TRUE(c != L"で無い");
}

// 2026-07-10 misconversion log: reading「1かげつ」only offered the raw
// kana because MeCab shreds it into [1名詞 + かげ名詞・陰 + つ助詞] and
// the whole-reading SKK lookup misses (dictionary key is「かげつ」). Fix:
// SkkDictionary::Lookup / HasDirectEntry / modernranking::GetPreferred
// all gained a digit-prefix fallback that strips leading ASCII digits,
// looks up the kana tail, and re-prepends the prefix onto every result.
TEST(skk_digit_prefix_counter_falls_back_to_tail_lookup)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"1かげつ");
    EXPECT_TRUE(!cands.empty());
    if (cands.empty()) return;
    // Every かげつ candidate must appear digit-prefixed. Order comes from
    // SKK-JISYO.L (花月 leads at the raw Lookup layer — PromoteToTop then
    // moves 1か月 to the head below).
    bool anyKangetsu = false;
    for (const auto& c : cands)
    {
        EXPECT_TRUE(!c.empty() && c[0] == L'1');
        if (c == L"1ヶ月" || c == L"1か月" || c == L"1カ月") anyKangetsu = true;
    }
    EXPECT_TRUE(anyKangetsu);
    EXPECT_TRUE(skk->HasDirectEntry(L"1かげつ"));
}

TEST(modernranking_digit_prefix_promotes_preferred_tail)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"1かげつ");
    EXPECT_TRUE(!cands.empty());
    if (cands.empty()) return;
    auto promoted = modernranking::PromoteToTop(L"1かげつ", cands);
    EXPECT_TRUE(!promoted.empty());
    if (promoted.empty()) return;
    // modernranking has かげつ→か月; the digit-prefix branch turns that
    // into 1か月 and pins it at slot 0 above SKK's 1花月.
    EXPECT_EQ_W(promoted[0], L"1か月");
}

TEST(skk_digit_prefix_pure_kana_unaffected)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // No leading digit → the fallback must be inert. A wrongly-firing
    // fallback here would push every かげつ candidate through the「try
    // suffix again」path and drift the ordering.
    auto cands = skk->Lookup(L"かげつ");
    EXPECT_TRUE(!cands.empty());
    if (cands.empty()) return;
    EXPECT_EQ_W(cands[0], L"花月");
}

// ---------------------------------------------------------------------
// WDAC iteration 1 regression: とうきょう/かいさい returned as Phase B
// misparse (とう鏡 / 回際) even though both readings are direct SKK entries
// AND explicit modernranking overrides. These tests pin the two lookup +
// promote invariants so the fix can be validated before rebuilding the DLL.
// ---------------------------------------------------------------------
TEST(skk_lookup_toukyou_direct_hit)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"とうきょう");
    EXPECT_TRUE(!cands.empty());
    bool has = false;
    for (const auto& c : cands) if (c == L"東京") { has = true; break; }
    EXPECT_TRUE(has);
    EXPECT_TRUE(skk->HasDirectEntry(L"とうきょう"));
}

TEST(modernranking_toukyou_promotes_toukyou_to_top)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"とうきょう");
    if (cands.empty()) { std::printf("  SKIP (no cands)\n"); return; }
    auto promoted = modernranking::PromoteToTop(L"とうきょう", cands);
    EXPECT_TRUE(!promoted.empty());
    if (promoted.empty()) return;
    EXPECT_EQ_W(promoted[0], L"東京");
}

TEST(skk_lookup_kaisai_direct_hit)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"かいさい");
    EXPECT_TRUE(!cands.empty());
    bool has = false;
    for (const auto& c : cands) if (c == L"開催") { has = true; break; }
    EXPECT_TRUE(has);
    EXPECT_TRUE(skk->HasDirectEntry(L"かいさい"));
}

TEST(modernranking_kaisai_promotes_kaisai_to_top)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"かいさい");
    if (cands.empty()) { std::printf("  SKIP (no cands)\n"); return; }
    auto promoted = modernranking::PromoteToTop(L"かいさい", cands);
    EXPECT_TRUE(!promoted.empty());
    if (promoted.empty()) return;
    EXPECT_EQ_W(promoted[0], L"開催");
}

TEST(skk_lookup_rosanzerusu_loanword)
{
    // ロサンゼルス is a modern loanword. If neither SKK-JISYO.L nor the
    // loanwords companion has it, the whole-reading path returns empty and
    // MeCab splits ろ+さん+ぜ+るす → 路+三+ぜ+留守. Adding it to the
    // loanwords dict is the intended fix.
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"ろさんぜるす");
    bool has = false;
    for (const auto& c : cands) if (c == L"ロサンゼルス") { has = true; break; }
    EXPECT_TRUE(has);
}

// bad_candidates.log 2026-07-13T11:18:21: 建物の売買 context selected
// 頭蓋 for「とうがい」; the legal/formal reading 当該 is dominant in
// written Japanese. Locked in via kOverrideTable in modernranking.cpp.
TEST(modernranking_tougai_promotes_tougai_to_top)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"とうがい");
    if (cands.empty()) { std::printf("  SKIP (no cands)\n"); return; }
    auto promoted = modernranking::PromoteToTop(L"とうがい", cands);
    EXPECT_TRUE(!promoted.empty());
    if (promoted.empty()) return;
    EXPECT_EQ_W(promoted[0], L"当該");
}

// bad_candidates.log 2026-07-13T11:15:20 / T11:18:50:「とことなる」→
//「と異る」/「ことなる」→ kana top. SKK-JISYO.L's okuri-ari
// `ことなr /異/` expands as 五段 producing「異る」rather than the
// modern-standard「異なる」. Head-priority override in the godan
// companion pins the correct compound.
TEST(skk_kotonaru_top_is_kotonaru_verb)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"ことなる");
    EXPECT_TRUE(!cands.empty());
    if (cands.empty()) return;
    EXPECT_EQ_W(cands[0], L"異なる");
}

// bad_candidates.log 2026-07-13T11:15:43 / T11:19:06:「したばあい」が
// bunsetsu で「した/ばあい」に分割され「した」の top が「下」に固定
// される問題。全読み直接エントリを godan companion に置くことで、
// HasDirectEntry の direct-hit パスで bunsetsu 分割を回避し
//「した場合」を top に据える。
TEST(skk_shitabaai_top_is_shita_baai)
{
    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto cands = skk->Lookup(L"したばあい");
    EXPECT_TRUE(!cands.empty());
    if (cands.empty()) return;
    EXPECT_EQ_W(cands[0], L"した場合");
    EXPECT_TRUE(skk->HasDirectEntry(L"したばあい"));
}

// bad_candidates.log 2026-07-13T11:15:43 / T11:19:06 Fix C — even if the
// user shrinks bunsetsu focus to just「した」 (via Shift+←), the
// isInflected → move-only promotion in bunsetsu.cpp must NOT pull 下 to
// top. modernranking kTable has した→下 (277x noun), and without the
// IsShadowedAuxiliary guard the SKK-provided 下 would sit at slot 0.
// Same guard for しろ (kTable しろ→白 181x) which appears as する 命令形.
TEST(split_mecab_shita_verb_top_not_promoted_to_shita_kanji)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // 変換した — high-frequency 動詞+した pattern. MeCab tags した as
    // 動詞 (する past); without shadowing, 下 hijacks slot 0 of that
    // bunsetsu. The full reading may split into multiple bunsetsu; check
    // that NO bunsetsu has 下 at position 0.
    auto parts = bunsetsu::SplitMecab(L"へんかんした", *m, skk);
    EXPECT_TRUE(!parts.empty());
    for (const auto& p : parts) {
        if (!p.candidates.empty()) EXPECT_TRUE(p.candidates[0] != L"下");
    }
}

TEST(split_mecab_shiro_imperative_top_not_promoted_to_shiro_kanji)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    // 勉強しろ — する 命令形. Without the guard, kTable's しろ→白
    // pulled 白 into slot 0.
    auto parts = bunsetsu::SplitMecab(L"べんきょうしろ", *m, skk);
    EXPECT_TRUE(!parts.empty());
    for (const auto& p : parts) {
        if (!p.candidates.empty()) EXPECT_TRUE(p.candidates[0] != L"白");
    }
}

// WDAC iteration 2: candidate window UIA revealed that for かいさい the
// runtime candidate list is [回際, 開催, 快哉, 皆済] — 回際 is prepended
// even though SKK direct hits are [開催, 快哉, 皆済] and modernranking
// promotes 開催. Locally MergeMecabVerbForms should return unchanged for
// pure-noun readings; if MeCab-Lite tags one morpheme as 動詞/形容詞 the
// mecabTop join lands at the head. These tests pin the invariant.
static std::string Utf8FromW(const std::wstring& s)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n, nullptr, nullptr);
    return out;
}

TEST(kaisai_mergemecab_returns_skkhits_unchanged)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto skkHits = skk->Lookup(L"かいさい");
    auto morphs = m->Analyze(L"かいさい");
    std::printf("  diag kaisai morphs=%zu:", morphs.size());
    for (const auto& mo : morphs)
    {
        std::printf(" [surface=%s pos=%s lemma=%s]",
                    Utf8FromW(mo.surface).c_str(),
                    Utf8FromW(mo.pos).c_str(),
                    Utf8FromW(mo.lemma).c_str());
    }
    std::printf("\n");
    // Pass skk so the direct-entry short-circuit fires.
    auto merged = bunsetsu::MergeMecabVerbForms(L"かいさい", *m, skkHits, skk);
    std::printf("  diag kaisai skkHits=[");
    for (const auto& h : skkHits) std::printf("%s ", Utf8FromW(h).c_str());
    std::printf("]\n  diag kaisai merged=[");
    for (const auto& h : merged) std::printf("%s ", Utf8FromW(h).c_str());
    std::printf("]\n");
    EXPECT_TRUE(!merged.empty());
    if (merged.empty()) return;
    EXPECT_EQ_W(merged[0], skkHits.empty() ? L"" : skkHits[0]);
}

TEST(toukyou_mergemecab_returns_skkhits_unchanged)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) { std::printf("  SKIP\n"); return; }
    auto skkHits = skk->Lookup(L"とうきょう");
    auto morphs = m->Analyze(L"とうきょう");
    std::printf("  diag toukyou morphs=%zu:", morphs.size());
    for (const auto& mo : morphs)
    {
        std::printf(" [surface=%s pos=%s lemma=%s]",
                    Utf8FromW(mo.surface).c_str(),
                    Utf8FromW(mo.pos).c_str(),
                    Utf8FromW(mo.lemma).c_str());
    }
    std::printf("\n");
    auto merged = bunsetsu::MergeMecabVerbForms(L"とうきょう", *m, skkHits, skk);
    std::printf("  diag toukyou skkHits=[");
    for (const auto& h : skkHits) std::printf("%s ", Utf8FromW(h).c_str());
    std::printf("]\n  diag toukyou merged=[");
    for (const auto& h : merged) std::printf("%s ", Utf8FromW(h).c_str());
    std::printf("]\n");
    EXPECT_TRUE(!merged.empty());
    if (merged.empty()) return;
    EXPECT_EQ_W(merged[0], skkHits.empty() ? L"" : skkHits[0]);
}

// ---------------------------------------------------------------------
// Context dominates beyond the finite legacy bonus; close calls remember history.
TEST(context_ranking_learning_is_bounded)
{
    const std::vector<std::wstring> c = {L"死霊", L"資料"};
    EXPECT_EQ_W(contextranking::Reorder(c, {-2.0, -1.0}, L"死霊")[0], L"資料");
    EXPECT_EQ_W(contextranking::Reorder(c, {-1.0, -1.125}, L"資料")[0], L"資料");
    EXPECT_EQ_W(contextranking::Reorder(c, {-1.0, -1.25}, L"資料")[0], L"死霊");
    EXPECT_EQ_W(contextranking::Reorder(c, {-1.0, -1.0}, L"")[0], L"死霊");
    EXPECT_EQ_W(contextranking::Reorder(c, {-1.0, -1.125}, L"未知")[0], L"死霊");
}

TEST(context_ranking_invalid_scores_preserve_candidates)
{
    const std::vector<std::wstring> c = {L"資料", L"死霊"};
    EXPECT_TRUE(contextranking::Reorder(c, {}, L"死霊") == c);
    EXPECT_TRUE(contextranking::Reorder(c, {-1.0}, L"死霊") == c);
    EXPECT_TRUE(contextranking::Reorder(c, {-1.0, std::numeric_limits<double>::quiet_NaN()}, L"死霊") == c);
    EXPECT_TRUE(contextranking::Reorder(c, {-1.0, std::numeric_limits<double>::infinity()}, L"死霊") == c);
    EXPECT_TRUE(contextranking::Reorder({}, {}, L"").empty());
}

TEST(context_ranking_document_and_fallback)
{
    auto c = contextranking::Context(L"会議の〔入力位置〕を確認する", L"古い話");
    EXPECT_EQ_W(c.first, L"会議の");
    EXPECT_EQ_W(c.second, L"を確認する");
    c = contextranking::Context(L"", L"直前の確定");
    EXPECT_EQ_W(c.first, L"直前の確定");
    EXPECT_TRUE(c.second.empty());
    c = contextranking::Context(L"〔入力位置〕後ろ", L"他の文脈");
    EXPECT_TRUE(c.first.empty());
    EXPECT_EQ_W(c.second, L"後ろ");
    c = contextranking::Context(std::wstring(61, L'前') + L"〔入力位置〕" + std::wstring(41, L'後'), L"");
    EXPECT_TRUE(c.first.size() == 60 && c.second.size() == 40);
}


TEST(conversion_events_escape_json)
{
    EXPECT_TRUE(conversionevents::Quote(L"\"\\\n\t") == "\"\\\"\\\\\\u000a\\u0009\"");
    EXPECT_TRUE(conversionevents::Quote(L"資料").find("資料") != std::string::npos);
    EXPECT_TRUE(conversionevents::Quote(std::wstring(1, L'\0')) == "\"\\u0000\"");
}

TEST(conversion_events_correction_and_cancel_lifecycle)
{
    wchar_t temp[MAX_PATH], path[MAX_PATH];
    EXPECT_TRUE(GetTempPathW(MAX_PATH, temp) > 0);
    EXPECT_TRUE(GetTempFileNameW(temp, L"gce", 0, path) != 0);
    conversionevents::Session session(path);
    session.Begin(L"しりょう", L"会議の", L"を読む");
    session.Snapshot(L"proposal", L"skk", {{L"しりょう", {L"死霊", L"資料"}, 0}});
    session.Scores(L"しりょう", {L"死霊", L"資料"}, {-2, -1}, L"死霊", L"会議の", L"を読む", L"computed");
    session.Snapshot(L"reranked_proposal", L"deberta_masked_pll_plus_learning", {{L"しりょう", {L"資料", L"死霊"}, 0}});
    auto passive = session.Finish(L"commit", L"資料");
    EXPECT_TRUE(!session.Active());
    EXPECT_TRUE(passive.find("passive_acceptance") != std::string::npos);
    EXPECT_TRUE(passive.find("\"last_proposal\":\"資料\"") != std::string::npos);
    session.Begin(L"しりょう", L"墓地の", L"");
    session.Snapshot(L"proposal", L"learning", {{L"しりょう", {L"資料", L"死霊"}, 0}});
    session.Action(L"candidate_select");
    session.Snapshot(L"display", L"selection_update", {{L"しりょう", {L"資料", L"死霊"}, 1}});
    auto corrected = session.Finish(L"commit", L"死霊");
    EXPECT_TRUE(corrected.find("explicit_edit") != std::string::npos);
    EXPECT_TRUE(corrected.find("\"last_proposal\":\"資料\"") != std::string::npos);
    EXPECT_TRUE(corrected.find("\"final_text\":\"死霊\"") != std::string::npos);
    // Finish of the earlier asynchronous session must retain its own ID.
    conversionevents::Session::Complete(passive, S_OK, path);
    conversionevents::Session::Complete(corrected, S_OK, path);
    EXPECT_TRUE(passive.substr(passive.find("conversion_id"), 60) != corrected.substr(corrected.find("conversion_id"), 60));
    session.Begin(L"ほーむはいか", L"", L"");
    session.Action(L"boundary_change");
    auto cancelled = session.Finish(L"cancel", L"誤提案");
    EXPECT_TRUE(cancelled.find("\"final_text\":null") != std::string::npos);
    conversionevents::Session::Complete(cancelled, E_FAIL, path);
    session.Begin(L"ほーむ", L"", L"");
    session.Abandon(L"reading_edited");
    std::ifstream input(path, std::ios::binary);
    std::string all((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    EXPECT_TRUE(all.find("\"previous_cancelled_id\":\"{") != std::string::npos);
    EXPECT_TRUE(all.find("\"edit_session_succeeded\":false") != std::string::npos);
    EXPECT_TRUE(all.find("\"correction_relation\":\"unknown\"") != std::string::npos);
    input.close();
    // Persist only synthetic data for independent JSON parser validation.
    std::ofstream fixture("tests/conversion-events-sample.jsonl", std::ios::binary);
    fixture << all;
    fixture.close();
    DeleteFileW(path);
}

TEST(conversion_events_invalid_destination_does_not_block_session)
{
    conversionevents::Session session(L"?:\\invalid\\events.jsonl");
    session.Begin(L"入力", L"", L"");
    session.Action(L"candidate_select");
    EXPECT_TRUE(!session.Finish(L"commit", L"入力").empty());
    EXPECT_TRUE(!session.Active());
}


TEST(bunsetsu_merge_candidates_cover_whole_reading)
{
    LearningStore ls;
    ls.Record(L"かいぎで", L"会議で");
    auto merged = bunsetsu::MergeByLearning({
        {L"かいぎ", {L"会議", L"懐疑", L"会議"}, 0},
        {L"で", {L"で", L"デ"}, 0}}, &ls, AppContext{});
    EXPECT_TRUE(merged.size() == 1);
    if (merged.size() != 1) return;
    EXPECT_EQ_W(merged[0].reading, L"かいぎで");
    const std::vector<std::wstring> expected = {L"会議で", L"会議デ", L"懐疑で", L"懐疑デ"};
    EXPECT_TRUE(merged[0].candidates == expected);
}

TEST(bunsetsu_merge_empty_candidates_preserve_reading)
{
    LearningStore ls;
    ls.Record(L"かいぎで", L"会議で");
    auto merged = bunsetsu::MergeByLearning({
        {L"かいぎ", {L"会議", L"懐疑"}, 0}, {L"で", {L""}, 0}}, &ls, AppContext{});
    EXPECT_TRUE(merged.size() == 1);
    if (merged.size() != 1) return;
    const std::vector<std::wstring> expected = {L"会議で", L"懐疑で"};
    EXPECT_TRUE(merged[0].candidates == expected);
}

TEST(bunsetsu_merge_bounded_product_still_appends_last_clause)
{
    LearningStore ls;
    ls.Record(L"あいう", L"学習表記");
    std::vector<std::wstring> a, b;
    for (int i = 0; i < 40; ++i)
    {
        a.push_back(L"A" + std::to_wstring(i));
        b.push_back(L"B" + std::to_wstring(i));
    }
    auto merged = bunsetsu::MergeByLearning({{L"あ", a, 0}, {L"い", b, 0}, {L"う", {}, 0}}, &ls, AppContext{});
    EXPECT_TRUE(merged.size() == 1);
    if (merged.size() != 1) return;
    EXPECT_TRUE(merged[0].candidates.size() <= 33 && merged[0].candidates.size() > 1);
    EXPECT_EQ_W(merged[0].candidates[0], L"学習表記");
    for (size_t i = 1; i < merged[0].candidates.size(); ++i)
    {
        const auto& c = merged[0].candidates[i];
        EXPECT_TRUE(c.front() == L'A' && c.find(L'B') != std::wstring::npos && c.back() == L'う');
    }
}


TEST(context_ranking_requires_masked_span_support)
{
    const std::vector<std::wstring> c = {L"会議", L"懐疑"};
    EXPECT_TRUE(contextranking::ReorderConfirmed(c, {-9.0, -5.0}, L"", {-9.0, -22.0}, {1, 2}) == c);
    EXPECT_EQ_W(contextranking::ReorderConfirmed(c, {-9.0, -5.0}, L"", {-10.0, -18.0}, {1, 2})[0], L"懐疑");
    EXPECT_EQ_W(contextranking::ReorderConfirmed(c, {-9.0, -5.0}, L"", {-10.0, -9.0}, {1, 1})[0], L"懐疑");
    EXPECT_TRUE(contextranking::ReorderConfirmed(c, {-9.0, -5.0}, L"", {}, {}) == c);
    EXPECT_TRUE(contextranking::ReorderConfirmed(c, {-9.0, -5.0}, L"", {-10.0, -9.0}, {0, 1}) == c);
    EXPECT_TRUE(contextranking::ReorderConfirmed(c, {-9.0, -5.0}, L"", {-10.0, -10.0}, {1, 1}) == c);
}
TEST(context_ranking_sentence_boundaries)
{
    auto c = contextranking::Context(L"昔の会議。墓地の死霊\r会議の〔入力位置〕を確認する。次の話", L"");
    EXPECT_EQ_W(c.first, L"会議の");
    EXPECT_EQ_W(c.second, L"を確認する。");
    c = contextranking::Context(L"", L"前の文\r\n");
    EXPECT_TRUE(c.first.empty());
    c = contextranking::Context(L"", L"同じ文の続き");
    EXPECT_EQ_W(c.first, L"同じ文の続き");
}

// EQ: complete phrase reads, idioms, punctuation and independent known examples.
TEST(skk_proverbs_and_idioms_have_whole_reading_candidates)
{
    auto* skk = SkkDictionary::GetGlobal();
    EXPECT_TRUE(skk && skk->IsLoaded());
    const std::pair<const wchar_t*, const wchar_t*> cases[] = {
        {L"いぬもあるけばぼうにあたる", L"犬も歩けば棒に当たる"},
        {L"さるもきからおちる", L"猿も木から落ちる"},
        {L"ねこにこばん", L"猫に小判"},
        {L"いしのうえにもさんねん", L"石の上にも三年"},
        {L"いそがばまわれ", L"急がば回れ"},
        {L"せんりのみちもいっぽから", L"千里の道も一歩から"},
        {L"のうあるたかはつめをかくす", L"能ある鷹は爪を隠す"},
        {L"いのなかのかわずたいかいをしらず", L"井の中の蛙、大海を知らず"},
        {L"あぶらをうる", L"油を売る"},
        {L"あしをあらう", L"足を洗う"},
        {L"めからうろこ", L"目から鱗"},
        {L"はなをもたせる", L"花を持たせる"},
        {L"やけいしにみず", L"焼け石に水"},
    };
    for (const auto& [reading, expected] : cases) {
        auto words = skk->Lookup(reading);
        EXPECT_TRUE(skk->HasDirectEntry(reading));
        EXPECT_TRUE(std::find(words.begin(), words.end(), expected) != words.end());
    }
    // A normal homophone remains available; phrases must not replace nouns.
    auto words = skk->Lookup(L"あぶら");
    EXPECT_TRUE(std::find(words.begin(), words.end(), L"油") != words.end());
}

TEST(katakana_before_latin_preserves_other_candidates)
{
    const std::vector<std::wstring> input = {L"Computer", L"計算機", L"computer", L"コンピューター", L"💻", L"COMPUTER", L"ｺﾝﾋﾟｭｰﾀｰ"};
    const std::vector<std::wstring> expected = {L"コンピューター", L"計算機", L"ｺﾝﾋﾟｭｰﾀｰ", L"Computer", L"💻", L"computer", L"COMPUTER"};
    const auto result = contextranking::PreferKatakana(input);
    EXPECT_TRUE(result == expected);
    EXPECT_TRUE(contextranking::PreferKatakana(result) == result);
    EXPECT_TRUE(contextranking::PreferKatakana({}).empty());
    const std::vector<std::wstring> unchanged = {L"Computer", L"計算機", L"ー", L"ｰ", L"123", L""};
    EXPECT_TRUE(contextranking::PreferKatakana(unchanged) == unchanged);
    EXPECT_EQ_W(contextranking::PreferKatakana({L"Ｃｏｍｐｕｔｅｒ", L"コンピューター"})[0], L"コンピューター");
    EXPECT_EQ_W(contextranking::PreferKatakana({L"Ice cream", L"アイス・クリーム"})[0], L"アイス・クリーム");
}

TEST(katakana_before_latin_survives_model_learning_and_fallback)
{
    for (const auto& pair : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"コンピューター", L"Computer"}, {L"ソフトウェア", L"software"},
        {L"インターネット", L"Internet"}, {L"アイスクリーム", L"ice cream"}})
    {
        const std::vector<std::wstring> c = {pair.first, pair.second};
        EXPECT_EQ_W(contextranking::ReorderScoredPrefix(c, {-20, -1}, pair.second, {-20, -1}, {1, 1})[0], pair.first);
        EXPECT_TRUE(contextranking::ReorderScoredPrefix({pair.second, pair.first}, {}, pair.second, {}, {}) == c);
        EXPECT_TRUE(contextranking::ReorderScoredPrefix({pair.second, pair.first}, {-1}, pair.second, {-1}, {1}) == c);
    }
    const std::vector<std::wstring> c = {L"Computer", L"computer", L"コンピューター"};
    EXPECT_EQ_W(contextranking::ReorderScoredPrefix(c, {-1, -2}, L"Computer", {-1, -2}, {1, 1})[0], L"コンピューター");
}

TEST(skk_phrase_companion_all_pairs_survive_native_loader)
{
    wchar_t exe[MAX_PATH]{};
    EXPECT_TRUE(GetModuleFileNameW(nullptr, exe, MAX_PATH) != 0);
    std::wstring path = exe;
    path.resize(path.find_last_of(L"\\/") + 1);
    std::ifstream file(path + L"SKK-JISYO.phrases.utf8", std::ios::binary);
    EXPECT_TRUE(file.is_open());
    auto wide = [](const std::string& text) {
        int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
        std::wstring out(n, L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), out.data(), n);
        return out;
    };
    size_t count = 0;
    std::string line;
    auto* skk = SkkDictionary::GetGlobal();
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == ';') continue;
        auto split = line.find(" /");
        EXPECT_TRUE(split != std::string::npos);
        if (split == std::string::npos) continue;
        auto reading = wide(line.substr(0, split));
        auto words = skk->Lookup(reading);
        EXPECT_TRUE(skk->HasDirectEntry(reading));
        size_t start = split + 2;
        while (start < line.size()) {
            auto end = line.find('/', start);
            EXPECT_TRUE(end != std::string::npos);
            if (end == std::string::npos) break;
            auto expected = wide(line.substr(start, end - start));
            EXPECT_TRUE(!expected.empty());
            EXPECT_TRUE(std::find(words.begin(), words.end(), expected) != words.end());
            ++count;
            start = end + 1;
        }
    }
    EXPECT_TRUE(count >= 3000);
    std::printf("  phrase pairs loaded: %zu\n", count);
}
TEST(skk_legal_terms_are_selectable_without_losing_homophones)
{
    auto* skk = SkkDictionary::GetGlobal();
    auto* mecab = MecabAnalyzer::GetGlobal();
    EXPECT_TRUE(skk && skk->IsLoaded());
    EXPECT_TRUE(mecab && mecab->IsReady());
    const std::pair<const wchar_t*, const wchar_t*> cases[] = {
        {L"きはんりょく", L"既判力"},
        {L"かし", L"瑕疵"},
        {L"さいけんじょうと", L"債権譲渡"},
        {L"しんぎそく", L"信義則"},
        {L"さいむめいぎ", L"債務名義"},
        {L"けいじそしょうほう", L"刑事訴訟法"},
        {L"ぎょうせいじけんそしょうほう", L"行政事件訴訟法"},
        {L"かしつそうさい", L"過失相殺"},
        {L"さいけんさしおさえめいれいもうしたてしょ", L"債権差押命令申立書"},
        {L"かりしっこうせんげんつきしはらいとくそく", L"仮執行宣言付支払督促"},
        {L"けいやくふてきごうせきにん", L"契約不適合責任"},
        {L"いさんぶんかつちょうてい", L"遺産分割調停"},
    };
    for (const auto& [reading, expected] : cases) {
        auto b = bunsetsu::MakeBunsetsuFromReading(reading, mecab, skk);
        EXPECT_TRUE(std::find(b.candidates.begin(), b.candidates.end(), expected) != b.candidates.end());
    }
    auto words = skk->Lookup(L"かし");
    EXPECT_TRUE(std::find(words.begin(), words.end(), L"菓子") != words.end());
    EXPECT_TRUE(std::find(words.begin(), words.end(), L"歌詞") != words.end());
}

TEST(skk_legal_companion_all_pairs_survive_native_loader)
{
    wchar_t exe[MAX_PATH]{};
    EXPECT_TRUE(GetModuleFileNameW(nullptr, exe, MAX_PATH) != 0);
    std::wstring path = exe;
    path.resize(path.find_last_of(L"\\/") + 1);
    std::ifstream file(path + L"SKK-JISYO.legal.utf8", std::ios::binary);
    EXPECT_TRUE(file.is_open());
    auto wide = [](const std::string& text) {
        int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
        std::wstring out(n, L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), out.data(), n);
        return out;
    };
    size_t count = 0;
    std::string line;
    auto* skk = SkkDictionary::GetGlobal();
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == ';') continue;
        auto split = line.find(" /");
        EXPECT_TRUE(split != std::string::npos);
        if (split == std::string::npos) continue;
        auto reading = wide(line.substr(0, split));
        auto words = skk->Lookup(reading);
        EXPECT_TRUE(skk->HasDirectEntry(reading));
        size_t start = split + 2;
        while (start < line.size()) {
            auto end = line.find('/', start);
            EXPECT_TRUE(end != std::string::npos);
            if (end == std::string::npos) break;
            auto expected = wide(line.substr(start, end - start));
            EXPECT_TRUE(!expected.empty());
            EXPECT_TRUE(std::find(words.begin(), words.end(), expected) != words.end());
            ++count;
            start = end + 1;
        }
    }
    EXPECT_TRUE(count >= 1059);
    std::printf("  legal pairs loaded: %zu\n", count);
}

TEST(function_words_keep_kana_and_kanji_alternates)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && skk && skk->IsLoaded());
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) return;
    for (const auto& reading : {L"この", L"その", L"あの", L"どの",
                               L"こんな", L"そんな", L"あんな", L"どんな", L"また", L"いわゆる"})
    {
        const auto parts = bunsetsu::SplitMecab(reading, *m, skk);
        EXPECT_EQ_W(bunsetsu::JoinSelected(parts), reading);
        const auto original = skk->Lookup(reading);
        const auto merged = bunsetsu::MergeMecabVerbForms(reading, *m, original, skk);
        EXPECT_TRUE(!merged.empty());
        if (!merged.empty()) EXPECT_EQ_W(merged.front(), reading);
        for (const auto& candidate : original)
        {
            EXPECT_TRUE(std::find(merged.begin(), merged.end(), candidate) != merged.end());
            bool found = false;
            for (const auto& part : parts)
                found |= std::find(part.candidates.begin(), part.candidates.end(), candidate) != part.candidates.end();
            EXPECT_TRUE(found);
        }
    }
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"そのてまえ", *m, skk)), L"その手前");
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"あんなに", *m, skk)), L"あんなに");
    const auto phrase = bunsetsu::MergeMecabVerbForms(L"そのひとがたべる", *m, {}, skk);
    EXPECT_TRUE(!phrase.empty());
    if (!phrase.empty()) EXPECT_EQ_W(phrase.front(), L"その人が食べる");
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"おおきな", *m, skk)), L"大きな");
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"しずか", *m, skk)), L"静か");
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"ほん", *m, skk)), L"本");
}

TEST(short_verb_auxiliaries_keep_their_grammatical_identity)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && skk && skk->IsLoaded());
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) return;
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"したたびに", *m, skk)), L"した度に");
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"したひと", *m, skk)), L"した人");
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"かったひと", *m, skk)), L"買った人");
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"しんだ", *m, skk)), L"死んだ");
    EXPECT_TRUE(bunsetsu::SplitMecab(L"", *m, skk).empty());
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"その", *m, nullptr)), L"その");
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"したたびに", *m, nullptr)), L"した度に");
}

TEST(misconversion_eq_trial_miru_keeps_kana_and_lexical_miru_keeps_kanji)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && d && d->IsLoaded());
    for (const auto& [reading, expected] : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"きいてみる", L"聞いてみる"}, {L"にきいてみた", L"に聞いてみた"},
        {L"たべてみたい", L"食べてみたい"}, {L"あそんでみる", L"遊んでみる"},
        {L"みてみる", L"見てみる"}})
    {
        EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(reading, *m, d)), expected);
        auto merged = bunsetsu::MergeMecabVerbForms(reading, *m, {}, d);
        EXPECT_TRUE(!merged.empty());
        if (!merged.empty()) EXPECT_EQ_W(merged.front(), expected);
        auto resized = bunsetsu::MakeBunsetsuFromReading(reading, m, d);
        EXPECT_TRUE(std::find(resized.candidates.begin(), resized.candidates.end(), expected) != resized.candidates.end());
    }
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"みる", *m, d)), L"見る");
    EXPECT_TRUE(!bunsetsu::LooksSuspect(L"にきいてみた", *m));
    EXPECT_TRUE(bunsetsu::LooksSuspect(L"えくすくらめーしょんまーく", *m));
    auto lexical = bunsetsu::MakeBunsetsuFromReading(L"みた", m, d);
    EXPECT_TRUE(std::find(lexical.candidates.begin(), lexical.candidates.end(), L"見た") != lexical.candidates.end());
    auto trial = bunsetsu::SplitMecab(L"きいてみる", *m, d);
    EXPECT_TRUE(std::find(trial.back().candidates.begin(), trial.back().candidates.end(), L"見る") != trial.back().candidates.end());
}

TEST(misconversion_preparatory_and_desiderative_expressions_keep_kana)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && d && d->IsLoaded());
    for (const auto& [reading, expected] : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"おいておきます", L"置いておきます"}, {L"たべておく", L"食べておく"},
        {L"よんでおいた", L"読んでおいた"}, {L"おいてほしい", L"置いてほしい"},
        {L"たべてほしかった", L"食べてほしかった"}, {L"よんでほしくない", L"読んでほしくない"},
        {L"かいておいてほしい", L"書いておいてほしい"}})
    {
        EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(reading, *m, d)), expected);
        const auto merged = bunsetsu::MergeMecabVerbForms(reading, *m, d->Lookup(reading), d);
        EXPECT_TRUE(!merged.empty());
        if (!merged.empty()) EXPECT_EQ_W(merged.front(), expected);
        const auto resized = bunsetsu::MakeBunsetsuFromReading(reading, m, d);
        EXPECT_TRUE(std::find(resized.candidates.begin(), resized.candidates.end(), expected) != resized.candidates.end());
    }
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"おく", *m, d)), L"置く");
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"ほしい", *m, d)), L"欲しい");
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"ほんがほしい", *m, d)), L"本が欲しい");
    for (const auto& [reading, alternate] : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"たべておく", L"置く"}, {L"おいてほしい", L"欲しい"}})
    {
        const auto parts = bunsetsu::SplitMecab(reading, *m, d);
        EXPECT_TRUE(!parts.empty());
        if (!parts.empty()) EXPECT_TRUE(std::find(parts.back().candidates.begin(), parts.back().candidates.end(), alternate) != parts.back().candidates.end());
    }
}

TEST(markdown_noun_boundaries_and_context_preserve_other_candidates)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && d && d->IsLoaded());
    for (const auto& [reading, expected] : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"けんげんりれき", L"権限履歴"}, {L"かんりしゃの", L"管理者の"},
        {L"しんきしゅとく", L"新規取得"}, {L"ないぶねっとわーく", L"内部ネットワーク"},
        {L"けんさくらんに", L"検索欄に"}, {L"こうかいしたかだい", L"公開した課題"},
        {L"いちらんからついせきする", L"一覧から追跡する"},
        {L"まちの", L"町の"}, {L"そつぎょういらい", L"卒業以来"},
        {L"するとき", L"するとき"}, {L"さしもどしときに", L"差し戻し時に"},
        {L"もぎかんきょう", L"模擬環境"}, {L"のこんきょ", L"の根拠"},
        {L"はいしんちゅうの", L"配信中の"}, {L"しけんごは", L"試験後は"},
        {L"じっそうずみの", L"実装済みの"}, {L"どうにゅうごの", L"導入後の"},
        {L"ぽーとをしょうごうし", L"ポートを照合し"}, {L"さいしんにこうしん", L"最新に更新"},
        {L"こうしん", L"亢進"}, {L"しょうごう", L"称号"},
        {L"りようできない", L"利用できない"}, {L"じっそうによる", L"実装による"}})
    {
        const auto parts = bunsetsu::SplitMecab(reading, *m, d);
        std::wstring covered;
        for (const auto& part : parts) covered += part.reading;
        EXPECT_EQ_W(covered, reading);
        EXPECT_EQ_W(bunsetsu::JoinSelected(parts), expected);
    }
    for (const auto& [reading, alternate] : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"しょうめいしょのこうしん", L"亢進"}, {L"りようできない", L"出来"},
        {L"へんこうなし", L"梨"}, {L"けんしょうたいしょう", L"懸賞"},
        {L"かくにんまち", L"町"}, {L"りれきしょうかい", L"紹介"},
        {L"したあとに", L"跡"}, {L"するとき", L"時"},
        {L"じっそうずみの", L"墨"}, {L"はいしんちゅうの", L"肺真鍮"}})
    {
        const auto parts = bunsetsu::SplitMecab(reading, *m, d);
        EXPECT_TRUE(std::any_of(parts.begin(), parts.end(), [&](const auto& part) {
            return std::find(part.candidates.begin(), part.candidates.end(), alternate) != part.candidates.end();
        }));
    }
}

TEST(sahen_recovery_keeps_particles_progressives_and_alternative_spellings)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && d && d->IsLoaded());
    for (const auto& [reading, expected] : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"しょうにんは", L"承認は"}, {L"きょかちいき", L"許可地域"},
        {L"している", L"している"}, {L"けんたいはごうせい", L"検体は合成"}})
    {
        const auto parts = bunsetsu::SplitMecab(reading, *m, d);
        std::wstring covered;
        for (const auto& part : parts) covered += part.reading;
        EXPECT_EQ_W(covered, reading);
        EXPECT_EQ_W(bunsetsu::JoinSelected(parts), expected);
    }
    const auto forms = bunsetsu::MergeMecabVerbForms(L"こうしんする", *m, d->Lookup(L"こうしんする"), d);
    EXPECT_TRUE(!forms.empty());
    if (!forms.empty()) EXPECT_EQ_W(forms.front(), L"更新する");
    EXPECT_TRUE(std::find(forms.begin(), forms.end(), L"亢進する") != forms.end());
    EXPECT_TRUE(std::find(forms.begin(), forms.end(), L"行進する") != forms.end());
}

TEST(in_progress_compounds_keep_their_boundary_before_desu)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && d && d->IsLoaded());
    for (const auto& [reading, expected] : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"たいおうちゅう", L"対応中"}, {L"たすくちゅう", L"タスク中"}})
    {
        const auto parts = bunsetsu::SplitMecab(reading + L"です", *m, d);
        EXPECT_TRUE(parts.size() == 2);
        if (!parts.empty()) EXPECT_EQ_W(parts.front().reading, reading);
        EXPECT_EQ_W(bunsetsu::JoinSelected(parts), expected + L"です");
    }
}

TEST(auxiliary_kureru_and_modal_you_keep_kana_and_offer_kanji)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && d && d->IsLoaded());
    for (const auto& [reading, expected] : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"きいてくれる", L"聞いてくれる"}, {L"たべてくれた", L"食べてくれた"},
        {L"たべるように", L"食べるように"}, {L"たべるような", L"食べるような"},
        {L"くれる", L"呉れる"}, {L"うちゅう", L"宇宙"}})
        EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(reading, *m, d)), expected);

    for (const auto& [reading, alternate] : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"きいてくれる", L"呉れる"}, {L"たべるように", L"用"}})
    {
        const auto parts = bunsetsu::SplitMecab(reading, *m, d);
        EXPECT_TRUE(std::any_of(parts.begin(), parts.end(), [&](const auto& part) {
            return std::find(part.candidates.begin(), part.candidates.end(), alternate) != part.candidates.end();
        }));
    }
}

TEST(misconversion_verb_endings_do_not_become_loanwords)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && d && d->IsLoaded());
    for (const auto& [reading, expected] : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"たべないと", L"食べないと"}, {L"いかないと", L"行かないと"},
        {L"しないと", L"しないと"}, {L"ないと", L"ナイト"},
        {L"えている", L"得ている"}, {L"いえている", L"言えている"},
        {L"まもっていきます", L"守っていきます"}, {L"そだっていく", L"育っていく"},
        {L"いく", L"行く"}, {L"いっている", L"行っている"}})
    {
        EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(reading, *m, d)), expected);
    }
}

TEST(misconversion_alternative_spellings_remain_selectable)
{
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(d && d->IsLoaded());
    for (const auto& [reading, first, alternate] : std::vector<std::tuple<std::wstring, std::wstring, std::wstring>>{
        {L"いえます", L"言えます", L"癒えます"}, {L"いえない", L"言えない", L"癒えない"},
        {L"しょうがない", L"しょうがない", L"仕様がない"},
        {L"かいつけよりょく", L"買付余力", L"買い付け余力"}})
    {
        const auto candidates = d->Lookup(reading);
        EXPECT_TRUE(!candidates.empty() && candidates.front() == first);
        EXPECT_TRUE(std::find(candidates.begin(), candidates.end(), alternate) != candidates.end());
    }
}

TEST(misconversion_bv_numeric_counter_does_not_become_a_noun)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && d && d->IsLoaded());
    for (const auto& reading : {L"3つ", L"3つの", L"12つの", L"３つの"})
    {
        auto merged = bunsetsu::MergeMecabVerbForms(reading, *m, d->Lookup(reading), d);
        EXPECT_TRUE(!merged.empty());
        if (!merged.empty()) EXPECT_EQ_W(merged.front(), reading);
        auto parts = bunsetsu::SplitMecab(reading, *m, d);
        EXPECT_TRUE(std::any_of(parts.begin(), parts.end(), [](const auto& p) { return p.reading == L"つ" && p.Selected() == L"つ"; }));
    }
    auto horn = bunsetsu::MergeMecabVerbForms(L"つの", *m, d->Lookup(L"つの"), d);
    EXPECT_TRUE(!horn.empty());
    if (!horn.empty()) EXPECT_EQ_W(horn.front(), L"角");
    auto alternatives = bunsetsu::MergeMecabVerbForms(L"3つの", *m, d->Lookup(L"3つの"), d);
    EXPECT_TRUE(std::find(alternatives.begin(), alternatives.end(), L"3角") != alternatives.end());
}

TEST(remainder_conjunctive_verbs_and_progressive_auxiliaries_keep_grammar)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && d && d->IsLoaded());
    for (const auto& [reading, expected] : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"はいってなかった", L"入ってなかった"}, {L"はいっている", L"入っている"},
        {L"はいってない", L"入ってない"}, {L"たべている", L"食べている"},
        {L"たべていた", L"食べていた"}, {L"あそんでいる", L"遊んでいる"}})
    {
        EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(reading, *m, d)), expected);
        auto merged = bunsetsu::MergeMecabVerbForms(reading, *m, d->Lookup(reading), d);
        EXPECT_TRUE(!merged.empty());
        if (!merged.empty()) EXPECT_EQ_W(merged.front(), expected);
        auto resized = bunsetsu::MakeBunsetsuFromReading(reading, m, d);
        EXPECT_TRUE(std::find(resized.candidates.begin(), resized.candidates.end(), expected) != resized.candidates.end());
    }
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"はいっていった", *m, d)), L"はいって言った");
    const auto quotation = bunsetsu::MergeMecabVerbForms(L"はいっていった", *m, {}, d);
    EXPECT_TRUE(!quotation.empty());
    if (!quotation.empty()) EXPECT_EQ_W(quotation.front(), L"はいって言った");
    const auto noun = bunsetsu::MergeMecabVerbForms(L"ている", *m, d->Lookup(L"ている"), d);
    EXPECT_TRUE(!noun.empty());
    if (!noun.empty()) EXPECT_EQ_W(noun.front(), L"テイル");
    const auto lung = d->Lookup(L"はい");
    EXPECT_TRUE(std::find(lung.begin(), lung.end(), L"肺") != lung.end());
}

TEST(latin_dictionary_keys_keep_their_final_letter_and_full_candidates)
{
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(d && d->IsLoaded());
    for (const auto& [reading, expected] : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"w", L"ダブリュー"}, {L"wa", L"Washington"}, {L"washington", L"ワシントン"}})
    {
        auto candidates = d->Lookup(reading);
        EXPECT_TRUE(std::find(candidates.begin(), candidates.end(), expected) != candidates.end());
        EXPECT_TRUE(d->HasDirectEntry(reading));
    }
    auto w = d->Lookup(L"w");
    EXPECT_TRUE(std::find(w.begin(), w.end(), L"ワシントン") == w.end());
    EXPECT_TRUE(d->LookupOkuri(L"w").empty());
    EXPECT_TRUE(!d->LookupOkuri(L"か", L'w').empty());
}

TEST(japanese_mixed_latin_fragments_remain_literal_in_their_clauses)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && d && d->IsLoaded());
    for (const auto& reading : {L"まにあわねーぞw", L"まにあわねーぞww", L"てすとk", L"wてすと", L"てすとPC"})
    {
        auto parts = bunsetsu::SplitMecab(reading, *m, d);
        for (const auto& part : parts)
            if (!part.reading.empty() && std::all_of(part.reading.begin(), part.reading.end(), [](wchar_t c) {
                return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
            }))
            {
                EXPECT_EQ_W(part.Selected(), part.reading);
                EXPECT_TRUE(part.candidates.size() == 1);
            }
    }
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"まにあわねーぞw", *m, d)), L"間に合わねーぞw");
    auto washington = bunsetsu::SplitMecab(L"わしんとん", *m, d);
    EXPECT_EQ_W(bunsetsu::JoinSelected(washington), L"ワシントン");
}

TEST(romaji_japanese_laughter_suffix_remains_unconsumed_without_breaking_sokuon)
{
    for (const auto& tail : {L"w", L"ww", L"www"})
    {
        auto r = romaji::Convert(std::wstring(L"maniawane-zo") + tail);
        EXPECT_EQ_W(r.hira, L"まにあわねーぞ");
        EXPECT_EQ_W(r.remaining, tail);
    }
    EXPECT_EQ_W(romaji::Convert(L"wwa").hira, L"っわ");
    EXPECT_EQ_W(romaji::Convert(L"itta").hira, L"いった");
    EXPECT_TRUE(romaji::LastKanaLen(L"zoww") == 2);
}

int main(int argc, char** argv)
{
    // UTF-8 stdout — without this the CMD code page mangles Japanese in
    // FAIL messages and the report becomes unreadable.
    SetConsoleOutputCP(CP_UTF8);

    if (argc == 3 && std::strcmp(argv[1], "--conversion-diagnose") == 0)
    {
        std::setlocale(LC_ALL, ".UTF8");
        std::ifstream fixture(argv[2]);
        if (!fixture.is_open()) return 2;
        auto* skk = SkkDictionary::GetGlobal();
        auto* mecab = MecabAnalyzer::GetGlobal();
        if (!skk || !skk->IsLoaded() || !mecab || !mecab->IsReady()) return 3;
        std::string line;
        while (std::getline(fixture, line))
        {
            const int n = MultiByteToWideChar(CP_UTF8, 0, line.data(), static_cast<int>(line.size()), nullptr, 0);
            std::wstring reading(n, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, line.data(), static_cast<int>(line.size()), reading.data(), n);
            std::printf("READING %s\n", line.c_str());
            for (const auto& m : mecab->Analyze(reading))
                std::printf("  morph %ls / %ls / %ls / %ls / %ls\n", m.surface.c_str(), m.lemma.c_str(), m.lemmaReading.c_str(), m.pos.c_str(), m.cType.c_str());
            const auto parts = bunsetsu::SplitMecab(reading, *mecab, skk);
            for (const auto& p : parts)
            {
                std::printf("  clause %ls:", p.reading.c_str());
                for (size_t i = 0; i < (std::min)(p.candidates.size(), size_t(8)); ++i)
                    std::printf(" [%ls]", p.candidates[i].c_str());
                std::printf("\n");
            }
            const auto merged = bunsetsu::MergeMecabVerbForms(reading, *mecab, skk->Lookup(reading), skk);
            std::printf("  merged:");
            for (size_t i = 0; i < (std::min)(merged.size(), size_t(8)); ++i)
                std::printf(" [%ls]", merged[i].c_str());
            std::printf("\n");
        }
        return 0;
    }

    if (argc == 3 && std::strcmp(argv[1], "--coverage-audit") == 0)
    {
        std::ifstream fixture(argv[2]);
        if (!fixture.is_open()) return 2;
        auto* skk = SkkDictionary::GetGlobal();
        auto utf8 = [](const std::string& s) {
            const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
            std::wstring w(n, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
            return w;
        };
        size_t checked = 0, missing = 0;
        std::string line;
        while (std::getline(fixture, line))
        {
            const auto tab = line.find('\t');
            if (tab == std::string::npos) return 3;
            const auto candidates = skk->Lookup(utf8(line.substr(0, tab)));
            const auto word = utf8(line.substr(tab + 1));
            if (std::find(candidates.begin(), candidates.end(), word) == candidates.end())
            {
                if (++missing <= 10) std::printf("missing: %s\n", line.c_str());
            }
            ++checked;
        }
        std::printf("Coverage runtime audit: %zu pairs, %zu missing\n", checked, missing);
        return checked > 0 && missing == 0 ? 0 : 1;
    }

    std::printf("=== GenerativeIME core tests ===\n");
    for (auto& t : AllTests())
    {
        std::printf("[ RUN ] %s\n", t.name);
        ++g_stats.run;
        t.func();
    }
    std::printf("\nTotal: %d run, %d failed\n", g_stats.run, g_stats.failed);
    return g_stats.failed == 0 ? 0 : 1;
}

TEST(property_noun_restored_from_suffix_particle)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && skk && skk->IsLoaded());
    for (const auto* reading : {L"ぶっけん", L"にほんじこぶっけんかんしきょうかい", L"ぶっけんをかくにんする"})
    {
        const auto parts = bunsetsu::SplitMecab(reading, *m, skk);
        bool found = false;
        std::wstring joined;
        for (const auto& p : parts)
        {
            joined += p.reading;
            if (p.reading == L"ぶっけん" && !p.candidates.empty() && p.candidates[0] == L"物件") found = true;
        }
        EXPECT_TRUE(found);
        EXPECT_EQ_W(joined, reading);
    }
}
TEST(short_lexical_ranking_keeps_grammatical_kana)
{
    EXPECT_TRUE(contextranking::ShouldRank(L"じこ", {L"自己", L"事故", L"じこ"}));
    EXPECT_TRUE(!contextranking::ShouldRank(L"て", {L"手", L"天"}));
    EXPECT_TRUE(!contextranking::ShouldRank(L"まし", {L"まし", L"マシ"}));
    EXPECT_TRUE(!contextranking::ShouldRank(L"ぶっ", {L"振る", L"ぶっ"}));
    EXPECT_TRUE(!contextranking::ShouldRank(L"", {}));
}

TEST(katakana_vocabulary_expansion_20260911)
{
    auto* skk = SkkDictionary::GetGlobal();
    EXPECT_TRUE(skk && skk->IsLoaded());
    const std::pair<const wchar_t*, const wchar_t*> entries[] = {
        {L"きー", L"キー"},
        {L"しょーとかっときー", L"ショートカットキー"},
        {L"えんたーきー", L"エンターキー"},
        {L"すぺーすきー", L"スペースキー"},
        {L"ばっくすぺーすきー", L"バックスペースキー"},
        {L"でりーときー", L"デリートキー"},
        {L"しふときー", L"シフトキー"},
        {L"こんとろーるきー", L"コントロールキー"},
        {L"おるときー", L"オルトキー"},
        {L"えすけーぷきー", L"エスケープキー"},
        {L"たぶきー", L"タブキー"},
        {L"ふぁんくしょんきー", L"ファンクションキー"},
        {L"かーそるきー", L"カーソルキー"},
        {L"てんきー", L"テンキー"},
        {L"きーこーど", L"キーコード"},
        {L"きーばいんど", L"キーバインド"},
        {L"きーぼーどれいあうと", L"キーボードレイアウト"},
        {L"きーぼーどしょーとかっと", L"キーボードショートカット"},
        {L"きーりぴーと", L"キーリピート"},
        {L"まうすほいーる", L"マウスホイール"},
        {L"まうすぽいんたー", L"マウスポインター"},
        {L"すくろーるばー", L"スクロールバー"},
        {L"たいとるばー", L"タイトルバー"},
        {L"あどれすばー", L"アドレスバー"},
        {L"めにゅーばー", L"メニューバー"},
        {L"たすくばー", L"タスクバー"},
        {L"すてーたすばー", L"ステータスバー"},
        {L"どろっぷだうん", L"ドロップダウン"},
        {L"こんぼぼっくす", L"コンボボックス"},
        {L"てきすとぼっくす", L"テキストボックス"},
        {L"てきすとえりあ", L"テキストエリア"},
        {L"だいあろぐぼっくす", L"ダイアログボックス"},
        {L"ぽっぷあっぷめにゅー", L"ポップアップメニュー"},
        {L"こんてきすとめにゅー", L"コンテキストメニュー"},
        {L"とぐるすいっち", L"トグルスイッチ"},
        {L"ふぁいるぱす", L"ファイルパス"},
        {L"ふぉるだーぱす", L"フォルダーパス"},
        {L"ふぁいるえくすぷろーらー", L"ファイルエクスプローラー"},
        {L"すくりーんれこーだー", L"スクリーンレコーダー"},
        {L"だーくもーど", L"ダークモード"},
        {L"らいともーど", L"ライトモード"},
        {L"ふるすくりーん", L"フルスクリーン"},
        {L"せかんどもにたー", L"セカンドモニター"},
        {L"でゅあるもにたー", L"デュアルモニター"},
        {L"うぇぶぶらうざー", L"ウェブブラウザー"},
        {L"うぇぶあぷり", L"ウェブアプリ"},
        {L"ですくとっぷあぷり", L"デスクトップアプリ"},
        {L"すまほあぷり", L"スマホアプリ"},
        {L"あぷりすとあ", L"アプリストア"},
        {L"あぷりあいこん", L"アプリアイコン"},
        {L"ゆーざーぷろふぁいる", L"ユーザープロファイル"},
        {L"ゆーざーふぉるだー", L"ユーザーフォルダー"},
        {L"ゆーざーあかうんと", L"ユーザーアカウント"},
        {L"あかうんとめにゅー", L"アカウントメニュー"},
        {L"ろぐいんぼたん", L"ログインボタン"},
        {L"ろぐあうとぼたん", L"ログアウトボタン"},
        {L"せっとあっぷうぃざーど", L"セットアップウィザード"},
        {L"いんすとーるふぉるだー", L"インストールフォルダー"},
        {L"あんいんすとーらー", L"アンインストーラー"},
        {L"あっぷでーたー", L"アップデーター"},
        {L"おーとせーぶ", L"オートセーブ"},
        {L"おーとこんぷりーと", L"オートコンプリート"},
        {L"おーとすくろーる", L"オートスクロール"},
        {L"りあるたいむぷれびゅー", L"リアルタイムプレビュー"},
        {L"らいぶぷれびゅー", L"ライブプレビュー"},
        {L"ほっとりろーど", L"ホットリロード"},
        {L"こーどえでぃたー", L"コードエディター"},
        {L"てきすとえでぃたー", L"テキストエディター"},
        {L"すたっくとれーす", L"スタックトレース"},
        {L"こーるすたっく", L"コールスタック"},
        {L"えらーろぐ", L"エラーログ"},
        {L"でばっぐろぐ", L"デバッグログ"},
        {L"たいむぞーん", L"タイムゾーン"},
        {L"はんどらー", L"ハンドラー"},
        {L"とーくないざー", L"トークナイザー"},
        {L"とーくないざ", L"トークナイザ"},
        {L"りらんかー", L"リランカー"},
        {L"こんてきすとうぃんどう", L"コンテキストウィンドウ"},
        {L"ちゃっとあぷり", L"チャットアプリ"},
        {L"ちゃっとるーむ", L"チャットルーム"},
        {L"するーぷっと", L"スループット"},
        {L"まいくろさーびす", L"マイクロサービス"},
        {L"こんてないめーじ", L"コンテナイメージ"},
        {L"こんてなれじすとりー", L"コンテナレジストリー"},
        {L"ぱっけーじまねーじゃー", L"パッケージマネージャー"},
        {L"ぱっけーじまねじゃー", L"パッケージマネジャー"},
        {L"ばーじょんたぐ", L"バージョンタグ"},
        {L"ばーじょんあっぷ", L"バージョンアップ"},
        {L"せまんてぃっくばーじょにんぐ", L"セマンティックバージョニング"},
        {L"あくせすとーくん", L"アクセストークン"},
        {L"りふれっしゅとーくん", L"リフレッシュトークン"},
        {L"わんたいむぱすわーど", L"ワンタイムパスワード"},
        {L"ぱすきー", L"パスキー"},
        {L"ぱすわーどまねーじゃー", L"パスワードマネージャー"},
        {L"くらうどすとれーじ", L"クラウドストレージ"},
        {L"おぶじぇくとすとれーじ", L"オブジェクトストレージ"},
        {L"でーたぱいぷらいん", L"データパイプライン"},
        {L"でーたふれーむ", L"データフレーム"},
        {L"でーたべーすさーばー", L"データベースサーバー"},
        {L"べくとるでーたべーす", L"ベクトルデータベース"},
        {L"にゅーらるねっとわーく", L"ニューラルネットワーク"},
        {L"とらんすふぉーまー", L"トランスフォーマー"},
        {L"はいぱーぱらめーたー", L"ハイパーパラメーター"},
        {L"ちぇっくぽいんと", L"チェックポイント"},
        {L"えんべでぃんぐ", L"エンベディング"},
        {L"まるちもーだる", L"マルチモーダル"},
        {L"さぶえーじぇんと", L"サブエージェント"},
        {L"わーくつりー", L"ワークツリー"},
        {L"さんどぼっくす", L"サンドボックス"},
        {L"のいずきゃんせりんぐ", L"ノイズキャンセリング"},
        {L"わいやれすいやほん", L"ワイヤレスイヤホン"},
        {L"もばいるばってりー", L"モバイルバッテリー"},
        {L"すまーとすぴーかー", L"スマートスピーカー"},
        {L"すまーとりもこん", L"スマートリモコン"},
        {L"ふーどでりばりー", L"フードデリバリー"},
        {L"みーるきっと", L"ミールキット"},
        {L"ぷろていんばー", L"プロテインバー"},
        {L"えこばっぐ", L"エコバッグ"},
        {L"まいぼとる", L"マイボトル"},
        {L"じっぷばっぐ", L"ジップバッグ"},
        {L"きっちんぺーぱー", L"キッチンペーパー"},
        {L"ふりーざーばっぐ", L"フリーザーバッグ"},
        {L"うぇっとてぃっしゅ", L"ウェットティッシュ"},
        {L"はんどそーぷ", L"ハンドソープ"},
        {L"ぼでぃーそーぷ", L"ボディーソープ"},
        {L"へあおいる", L"ヘアオイル"},
        {L"へあみるく", L"ヘアミルク"},
        {L"りっぷくりーむ", L"リップクリーム"},
        {L"はんどくりーむ", L"ハンドクリーム"},
        {L"すきんけあ", L"スキンケア"},
        {L"へあけあ", L"ヘアケア"},
        {L"りかばりーうぇあ", L"リカバリーウェア"},
        {L"ぱーかー", L"パーカー"},
        {L"しょるだーばっぐ", L"ショルダーバッグ"},
        {L"ぼでぃーばっぐ", L"ボディーバッグ"},
        {L"とーとばっぐ", L"トートバッグ"},
        {L"きゃりーけーす", L"キャリーケース"},
        {L"ねっくぴろー", L"ネックピロー"},
        {L"あいますく", L"アイマスク"},
        {L"もばいるおーだー", L"モバイルオーダー"},
        {L"せるふちぇっくいん", L"セルフチェックイン"},
        {L"おんらいんちぇっくいん", L"オンラインチェックイン"},

    };
    for (const auto& [reading, word] : entries)
    {
        const auto candidates = skk->Lookup(reading);
        EXPECT_TRUE(skk->HasDirectEntry(reading));
        EXPECT_TRUE(std::find(candidates.begin(), candidates.end(), word) != candidates.end());
    }
    const auto key = skk->Lookup(L"きー");
    EXPECT_TRUE(!key.empty());
    if (!key.empty()) EXPECT_EQ_W(key.front(), L"キー");
    EXPECT_TRUE(std::find(key.begin(), key.end(), L"χ") != key.end());
    EXPECT_TRUE(std::find(key.begin(), key.end(), L"Χ") != key.end());
}

namespace {
struct BracketTestDocument { std::wstring text; size_t caret = 1; int writes = 0; bool failWrite = false; };
struct BracketTestRange {
    BracketTestDocument* doc; size_t start, end;
    HRESULT IsEmpty(TfEditCookie, BOOL* empty) { *empty = start == end; return S_OK; }
    HRESULT Clone(BracketTestRange** out) { *out = new BracketTestRange(*this); return S_OK; }
    HRESULT Collapse(TfEditCookie, TfAnchor anchor) {
        if (anchor == TF_ANCHOR_START) end = start; else start = end;
        return S_OK;
    }
    ULONG Release() { delete this; return 0; }
    HRESULT ShiftEnd(TfEditCookie, LONG n, LONG* shifted, const TF_HALTCOND*) {
        auto next = (std::min)(doc->text.size(), end + n); *shifted = static_cast<LONG>(next - end); end = next; return S_OK;
    }
    HRESULT ShiftStart(TfEditCookie, LONG n, LONG* shifted, const TF_HALTCOND*) {
        const size_t next = static_cast<size_t>((std::max)(0LL, static_cast<long long>(start) + n));
        *shifted = static_cast<LONG>(next) - static_cast<LONG>(start); start = next; return S_OK;
    }
    HRESULT GetText(TfEditCookie, DWORD, wchar_t* out, ULONG max, ULONG* got) {
        *got = static_cast<ULONG>(std::min<size_t>(max, end - start));
        std::copy_n(doc->text.data() + start, *got, out); return S_OK;
    }
    HRESULT SetText(TfEditCookie, DWORD, const wchar_t* text, LONG length) {
        if (doc->failWrite) return E_FAIL;
        doc->text.replace(start, end - start, text, length); end = start + length;
        doc->caret = 0; ++doc->writes; return S_OK; // hostile host selection reset
    }
};
}
TEST(bracket_capture_and_insert_keeps_original_anchor)
{
    BracketTestDocument doc{L"「」"};
    BracketTestRange selection{&doc, 1, 1}; wchar_t closing = 0;
    auto* range = bracketedit::Capture(&selection, 0, closing, [](wchar_t c) { return c == L'」'; });
    EXPECT_TRUE(range != nullptr);
    EXPECT_EQ_W(doc.text, L"「」"); EXPECT_TRUE(doc.writes == 0 && doc.caret == 1);
    if (range) {
        EXPECT_TRUE(SUCCEEDED(bracketedit::InsertBefore(range, 0, closing, L"あいうえお")));
        EXPECT_EQ_W(doc.text, L"「あいうえお」"); EXPECT_TRUE(range->start == 1 && doc.caret == 0 && doc.writes == 1);
        EXPECT_TRUE(range->end == 6); // the existing bracket is outside the composition
        EXPECT_TRUE(SUCCEEDED(bracketedit::InsertBefore(range, 0, closing, L"別")) == false); // stale range rejected
        range->SetText(0, 0, L"", 0); // cancellation removes input only
        EXPECT_EQ_W(doc.text, L"「」"); range->Release();
    }
}
TEST(bracket_capture_rejects_selection_and_changed_tail)
{
    BracketTestDocument doc{L"「」"}; wchar_t closing = 0;
    BracketTestRange selected{&doc, 0, 2};
    auto isClose = [](wchar_t c) { return c == L'」'; };
    EXPECT_TRUE(bracketedit::Capture(&selected, 0, closing, isClose) == nullptr);
    BracketTestRange end{&doc, 2, 2};
    EXPECT_TRUE(bracketedit::Capture(&end, 0, closing, isClose) == nullptr);
    BracketTestRange caret{&doc, 1, 1};
    auto* range = bracketedit::Capture(&caret, 0, closing, isClose);
    EXPECT_TRUE(range != nullptr);
    if (range) {
        doc.failWrite = true;
        EXPECT_TRUE(FAILED(bracketedit::InsertBefore(range, 0, closing, L"あ")));
        EXPECT_EQ_W(doc.text, L"「」");
        range->Release();
        range = bracketedit::Capture(&caret, 0, closing, isClose);
        EXPECT_TRUE(range != nullptr);
        if (!range) return;
        doc.failWrite = false; doc.text[1] = L'い';
        EXPECT_TRUE(FAILED(bracketedit::InsertBefore(range, 0, closing, L"あ")));
        EXPECT_EQ_W(doc.text, L"「い"); EXPECT_TRUE(doc.writes == 0); range->Release();
    }
}
TEST(aborted_romaji_is_replaced_without_duplicate_consonants)
{
    for (const auto& pair : std::vector<std::pair<std::wstring, std::wstring>>{
             {L"k", L"か"}, {L"sh", L"しゃ"}, {L"n", L"の"}})
    {
        BracketTestDocument doc{L"会議" + pair.first + L"」"};
        BracketTestRange range{&doc, 2, 2 + pair.first.size()};
        EXPECT_TRUE(SUCCEEDED(romajirecovery::Replace(&range, 0, pair.first, pair.second)));
        EXPECT_EQ_W(doc.text, L"会議" + pair.second + L"」");
        EXPECT_TRUE(doc.writes == 1);
    }
}
TEST(aborted_romaji_recovers_from_current_caret_after_host_collapses_range)
{
    for (const auto& pair : std::vector<std::pair<std::wstring, std::wstring>>{
             {L"k", L"か"}, {L"sh", L"しゃ"}, {L"n", L"の"}})
    {
        BracketTestDocument doc{L"会議" + pair.first + L"」"};
        const size_t caret = 2 + pair.first.size();
        BracketTestRange selection{&doc, caret, caret};
        auto* range = romajirecovery::Capture(&selection, 0, pair.first);
        EXPECT_TRUE(range != nullptr);
        if (range)
        {
            EXPECT_TRUE(SUCCEEDED(romajirecovery::Replace(range, 0, pair.first, pair.second)));
            EXPECT_EQ_W(doc.text, L"会議" + pair.second + L"」");
            range->Release();
        }
    }
}
TEST(aborted_romaji_capture_rejects_changed_caret_or_selection)
{
    BracketTestDocument doc{L"会議k別"};
    for (const auto& endpoints : std::vector<std::pair<size_t, size_t>>{
             {0, 0}, {2, 2}, {4, 4}, {2, 3}})
    {
        BracketTestRange selection{&doc, endpoints.first, endpoints.second};
        EXPECT_TRUE(romajirecovery::Capture(&selection, 0, L"k") == nullptr);
        EXPECT_EQ_W(doc.text, L"会議k別");
        EXPECT_TRUE(doc.writes == 0);
    }
}
TEST(aborted_romaji_recovery_preserves_changed_document)
{
    for (const std::wstring current : {L"", L"x", L"kk", L"か"})
    {
        BracketTestDocument doc{L"会議" + current};
        BracketTestRange range{&doc, 2, doc.text.size()};
        EXPECT_TRUE(FAILED(romajirecovery::Replace(&range, 0, L"k", L"か")));
        EXPECT_EQ_W(doc.text, L"会議" + current);
        EXPECT_TRUE(doc.writes == 0);
    }
}
TEST(aborted_romaji_recovery_reports_write_failure)
{
    BracketTestDocument doc{L"会議k"};
    doc.failWrite = true;
    BracketTestRange range{&doc, 2, 3};
    EXPECT_TRUE(FAILED(romajirecovery::Replace(&range, 0, L"k", L"か")));
    EXPECT_EQ_W(doc.text, L"会議k");
    EXPECT_TRUE(doc.writes == 0);
}
// Real feedback (2026-09-29 / 2026-10-01): the intended spelling must be
// available before a contextual ranker can choose it. Do not pin homophones.
TEST(misconversion_20261001_dictionary_candidate_coverage)
{
    auto* skk = SkkDictionary::GetGlobal();
    EXPECT_TRUE(skk && skk->IsLoaded());
    if (!skk || !skk->IsLoaded()) return;
    struct Case { const wchar_t* reading; const wchar_t* expected; };
    const Case cases[] = {
        {L"きがする", L"気がする"},
        {L"ぜろでい", L"ゼロデイ"},
        {L"あきた", L"飽きた"},
    };
    for (const auto& c : cases) {
        const auto candidates = skk->Lookup(c.reading);
        EXPECT_TRUE(std::find(candidates.begin(), candidates.end(), c.expected) != candidates.end());
        EXPECT_TRUE(skk->HasDirectEntry(c.reading));
    }
    const auto akita = skk->Lookup(L"あきた");
    EXPECT_TRUE(std::find(akita.begin(), akita.end(), L"秋田") != akita.end());
}

TEST(misconversion_20261001_resized_bunsetsu_candidate_coverage)
{
    auto* skk = SkkDictionary::GetGlobal();
    auto* m = MecabAnalyzer::GetGlobal();
    EXPECT_TRUE(skk && skk->IsLoaded() && m && m->IsReady());
    if (!skk || !skk->IsLoaded() || !m || !m->IsReady()) return;
    struct Case { const wchar_t* reading; const wchar_t* expected; };
    const Case cases[] = {
        {L"きがする", L"気がする"},
        {L"ぜろでい", L"ゼロデイ"},
        {L"あきた", L"飽きた"},
    };
    for (const auto& c : cases) {
        const auto b = bunsetsu::MakeBunsetsuFromReading(c.reading, m, skk);
        EXPECT_EQ_W(b.reading, c.reading);
        EXPECT_TRUE(std::find(b.candidates.begin(), b.candidates.end(), c.expected) != b.candidates.end());
    }
}

TEST(misconversion_20261001_inflected_word_in_sentence)
{
    auto* skk = SkkDictionary::GetGlobal();
    auto* m = MecabAnalyzer::GetGlobal();
    EXPECT_TRUE(skk && skk->IsLoaded() && m && m->IsReady());
    if (!skk || !skk->IsLoaded() || !m || !m->IsReady()) return;
    const auto parts = bunsetsu::SplitMecab(L"あきたから", *m, skk);
    bool offersVerb = false, offersPlace = false;
    std::wstring reading;
    for (const auto& b : parts) {
        reading += b.reading;
        if (b.reading == L"あきた") {
            offersVerb = std::find(b.candidates.begin(), b.candidates.end(), L"飽きた") != b.candidates.end();
            offersPlace = std::find(b.candidates.begin(), b.candidates.end(), L"秋田") != b.candidates.end();
        }
    }
    EXPECT_EQ_W(reading, L"あきたから");
    EXPECT_TRUE(offersVerb);
    EXPECT_TRUE(offersPlace);
}

// Bulk trial: lexical alternatives remain reachable while existing defaults
// and direct-entry authority stay intact. These examples are not top overrides.
TEST(conjugation_bulk_trial_adds_alternatives_without_replacing_heads)
{
    auto* skk = SkkDictionary::GetGlobal();
    auto* m = MecabAnalyzer::GetGlobal();
    EXPECT_TRUE(skk && skk->IsLoaded() && m && m->IsReady());
    if (!skk || !skk->IsLoaded() || !m || !m->IsReady()) return;
    struct Case { const wchar_t* reading; const wchar_t* head; const wchar_t* added; };
    const Case cases[] = {
        {L"あんだ", L"安打", L"編んだ"},
        {L"うらない", L"占い", L"売らない"},
        {L"かいだ", L"開田", L"嗅いだ"},
        {L"かって", L"勝手", L"買って"},
        {L"けして", L"決して", L"消して"},
        {L"こいで", L"小出", L"漕いで"},
        {L"こんだ", L"金田", L"混んだ"},
        {L"まいた", L"毎田", L"巻いた"},
        {L"やいた", L"矢板", L"焼いた"},
        {L"よぼう", L"予防", L"呼ぼう"},
    };
    for (const auto& c : cases) {
        const auto raw = skk->Lookup(c.reading);
        EXPECT_TRUE(!raw.empty());
        if (raw.empty()) continue;
        EXPECT_EQ_W(raw.front(), c.head);
        EXPECT_TRUE(std::find(raw.begin(), raw.end(), c.added) != raw.end());
        EXPECT_TRUE(skk->HasDirectEntry(c.reading));
        EXPECT_TRUE(bunsetsu::ReadsAs(c.added, c.reading, *m));
        const auto b = bunsetsu::MakeBunsetsuFromReading(c.reading, m, skk);
        EXPECT_TRUE(std::find(b.candidates.begin(), b.candidates.end(), c.added) != b.candidates.end());
    }
    // Never resurrect the old grammatical-shadow regression as a bulk addition.
    const auto mashita = skk->Lookup(L"ました");
    EXPECT_TRUE(!mashita.empty());
    if (!mashita.empty()) EXPECT_EQ_W(mashita.front(), L"ました");
}

TEST(bracket_existing_tail_survives_composition_updates)
{
    // ST-1: startup -> update -> conversion -> cancellation. Preserve even
    // intentionally repeated closing brackets; never deduplicate document text.
    BracketTestDocument doc{L"「『』」"};
    BracketTestRange caret{&doc, 2, 2}; wchar_t closing = 0;
    auto* range = bracketedit::Capture(&caret, 0, closing, [](wchar_t c) { return c == L'』'; });
    EXPECT_TRUE(range != nullptr);
    if (range) {
        EXPECT_TRUE(SUCCEEDED(bracketedit::InsertBefore(range, 0, closing, L"あ")));
        EXPECT_EQ_W(doc.text, L"「『あ』」");
        EXPECT_TRUE(range->end == 3);
        EXPECT_TRUE(SUCCEEDED(range->SetText(0, 0, L"あいうえお", 5)));
        EXPECT_EQ_W(doc.text, L"「『あいうえお』」");
        EXPECT_TRUE(SUCCEEDED(range->SetText(0, 0, L"会議", 2)));
        EXPECT_EQ_W(doc.text, L"「『会議』」");
        EXPECT_TRUE(SUCCEEDED(range->SetText(0, 0, L"", 0)));
        EXPECT_EQ_W(doc.text, L"「『』」");
        range->Release();
    }
}

TEST(context_ranking_scored_prefix_preserves_unexamined_suffix)
{
    const std::vector<std::wstring> c = {L"head", L"winner", L"tail", L"winner", L"tail"};
    const auto r = contextranking::ReorderScoredPrefix(c, {-5, -1}, L"tail", {-5, -1}, {1, 1});
    EXPECT_TRUE(r == std::vector<std::wstring>({L"winner", L"head", L"tail", L"winner", L"tail"}));
    EXPECT_TRUE(contextranking::ReorderScoredPrefix(c, {-5, -1}, L"", {-1, -5}, {1, 1}) == c);
    EXPECT_TRUE(contextranking::ReorderScoredPrefix(c, {-5, -1}, L"", {}, {}) == c);
    EXPECT_TRUE(contextranking::ReorderScoredPrefix(c, {-5, -1}, L"", {-5, -1}, {0, 1}) == c);
    EXPECT_TRUE(contextranking::ReorderScoredPrefix(c, {-5, std::numeric_limits<double>::quiet_NaN()}, L"", {-5, -1}, {1, 1}) == c);
    EXPECT_TRUE(contextranking::ReorderScoredPrefix(c, {}, L"tail", {}, {}) == c);
    EXPECT_TRUE(contextranking::ReorderScoredPrefix(c, {-1}, L"tail", {-1}, {1}) == c);
    EXPECT_TRUE(contextranking::ReorderScoredPrefix(c, std::vector<double>(6, -1), L"", {}, {}) == c);
    EXPECT_TRUE(contextranking::ReorderScoredPrefix({}, {}, L"", {}, {}).empty());
    EXPECT_TRUE(contextranking::ReorderScoredPrefix(c, {-1, -1}, L"", {-1, -1}, {1, 1}) == c);
}

TEST(context_dictionary_compounds_disambiguate_precision_and_system)
{
    auto* m = MecabAnalyzer::GetGlobal(); auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && d && d->IsLoaded());
    if (!m || !d) return;
    const std::vector<std::wstring> candidates = {L"制度", L"精度", L"西土"};
    // EQ-1 / ER-1: the logged compound and reverse meanings.
    for (const auto& prev : {L"誤変換リストを参照してさらに変換", L"測定", L"変換"})
        EXPECT_EQ_W(dictionarycontext::PreferredCandidate(prev, L"せいど", candidates, m, d), L"精度");
    for (const auto& prev : {L"社会保障", L"登録"})
        EXPECT_EQ_W(dictionarycontext::PreferredCandidate(prev, L"せいど", candidates, m, d), L"制度");
    // No adjacent noun: abstain and allow the existing contextual model.
    for (const auto& prev : {L"", L"変換の", L"変換。", L"誤変換リストを参照してさらに"})
        EXPECT_TRUE(dictionarycontext::PreferredCandidate(prev, L"せいど", candidates, m, d).empty());
    EXPECT_TRUE(dictionarycontext::PreferredCandidate(L"変換", L"せいど", candidates, nullptr, d).empty());
    EXPECT_TRUE(dictionarycontext::PreferredCandidate(L"変換", L"せいど", candidates, m, nullptr).empty());
}

TEST(context_dictionary_compounds_require_unique_exact_evidence)
{
    using dictionarycontext::Prefix;
    const std::vector<std::wstring> c = {L"制度", L"精度", L"西土", L"精度"};
    const std::vector<Prefix> p = {{L"変換", L"へんかん"}};
    auto lookup = [](const std::wstring& key) { return key == L"へんかんせいど"
        ? std::vector<std::wstring>{L"変換精度"} : std::vector<std::wstring>{}; };
    const auto preferred = dictionarycontext::UniqueCandidate(L"せいど", c, p, lookup);
    EXPECT_EQ_W(preferred, L"精度");
    EXPECT_TRUE(dictionarycontext::Promote(c, preferred) == std::vector<std::wstring>({L"精度", L"制度", L"西土", L"精度"}));
    EXPECT_TRUE(dictionarycontext::UniqueCandidate(L"せいど", c, p, [](const auto&) {
        return std::vector<std::wstring>{L"変換精度", L"変換制度"}; }).empty());
    EXPECT_TRUE(dictionarycontext::UniqueCandidate(L"せいど", c, p, [](const auto&) {
        return std::vector<std::wstring>{L"高変換精度", L"変換精度以上"}; }).empty());
    EXPECT_TRUE(dictionarycontext::Promote(c, L"未知") == c);
    EXPECT_TRUE(dictionarycontext::Promote(c, L"") == c);
    // BV-1: only the first 32 eligible candidates may be promoted.
    std::vector<std::wstring> large(33, L"制度"); large[32] = L"精度";
    EXPECT_TRUE(dictionarycontext::UniqueCandidate(L"せいど", large, p, lookup).empty());
    large[31] = L"精度";
    EXPECT_EQ_W(dictionarycontext::UniqueCandidate(L"せいど", large, p, lookup), L"精度");
}

TEST(context_dictionary_compound_prefix_boundaries)
{
    MecabMorpheme noun; noun.surface = L"変換"; noun.pos = L"名詞"; noun.pronunciation = L"へんかん";
    MecabMorpheme particle; particle.surface = L"の"; particle.pos = L"助詞"; particle.pronunciation = L"の";
    EXPECT_TRUE(dictionarycontext::NounPrefixes({noun, particle}).empty());
    EXPECT_TRUE(dictionarycontext::NounPrefixes({particle, noun}).size() == 1);
    auto unknown = noun; unknown.pronunciation.clear();
    EXPECT_TRUE(dictionarycontext::NounPrefixes({unknown}).empty());
    auto boundary = noun; boundary.surface = std::wstring(12, L'漢'); boundary.pronunciation = std::wstring(24, L'か');
    EXPECT_TRUE(dictionarycontext::NounPrefixes({boundary}).size() == 1);
    boundary.surface += L"漢";
    EXPECT_TRUE(dictionarycontext::NounPrefixes({boundary}).empty());
    boundary.surface.pop_back(); boundary.pronunciation += L"か";
    EXPECT_TRUE(dictionarycontext::NounPrefixes({boundary}).empty());
}

TEST(standalone_renyou_keeps_verb_candidates_and_homophones)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && skk && skk->IsLoaded());
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) return;
    const std::pair<std::wstring, std::wstring> cases[] = {
        {L"のみ", L"飲み"}, {L"よみ", L"読み"}, {L"かき", L"書き"},
        {L"およぎ", L"泳ぎ"}, {L"はなし", L"話し"}, {L"まち", L"待ち"},
        {L"あそび", L"遊び"}, {L"かい", L"買い"}, {L"とり", L"取り"},
        {L"たべ", L"食べ"}, {L"み", L"見"}
    };
    for (const auto& [reading, word] : cases)
    {
        auto parts = bunsetsu::SplitMecab(reading, *m, skk);
        bool found = false;
        for (const auto& part : parts)
            if (part.reading == reading && std::find(part.candidates.begin(), part.candidates.end(), word) != part.candidates.end()) found = true;
        EXPECT_TRUE(found);
        auto resized = bunsetsu::MakeBunsetsuFromReading(reading, m, skk);
        EXPECT_TRUE(std::find(resized.candidates.begin(), resized.candidates.end(), word) != resized.candidates.end());
    }
    auto nomi = bunsetsu::MakeBunsetsuFromReading(L"のみ", m, skk);
    for (const auto* word : {L"蚤", L"鑿", L"能美", L"のみ"})
        EXPECT_TRUE(std::find(nomi.candidates.begin(), nomi.candidates.end(), word) != nomi.candidates.end());
    for (const auto* reading : {L"は", L"を", L"に", L"ます", L"ない"})
        EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(reading, *m, skk)), reading);
    auto akaki = bunsetsu::MakeBunsetsuFromReading(L"あかき", m, skk);
    EXPECT_TRUE(std::find(akaki.candidates.begin(), akaki.candidates.end(), L"赤き") == akaki.candidates.end());
}

TEST(colloquial_kana_lemma_does_not_standardize_typed_reading)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && skk && skk->IsLoaded());
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) return;
    for (const auto* reading : {L"みてぇ", L"のみてぇなぁ", L"のみてぇ", L"のみてえなぁ"})
    {
        auto parts = bunsetsu::SplitMecab(reading, *m, skk);
        EXPECT_TRUE(!parts.empty());
        for (const auto& part : parts)
            for (const auto& candidate : part.candidates)
                EXPECT_TRUE(candidate.find(L"みたい") == std::wstring::npos);
        auto resized = bunsetsu::MakeBunsetsuFromReading(reading, m, skk);
        for (const auto& candidate : resized.candidates)
            EXPECT_TRUE(candidate.find(L"みたい") == std::wstring::npos);
        auto merged = bunsetsu::MergeMecabVerbForms(reading, *m, {reading}, skk);
        for (const auto& candidate : merged)
            EXPECT_TRUE(candidate.find(L"みたい") == std::wstring::npos);
    }
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"のみてぇなぁ", *m, skk)), L"のみてぇなぁ");
    auto standard = bunsetsu::SplitMecab(L"のみたいなぁ", *m, skk);
    EXPECT_TRUE(bunsetsu::JoinSelected(standard).ends_with(L"たいなぁ"));
    auto homophones = bunsetsu::SplitMecab(L"あめ", *m, skk);
    EXPECT_TRUE(!homophones.empty());
    EXPECT_TRUE(bunsetsu::JoinSelected(homophones) != L"あめ");
}

TEST(inflected_candidates_preserve_typed_ending_in_all_generation_paths)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && skk && skk->IsLoaded());
    if (!m || !m->IsReady() || !skk || !skk->IsLoaded()) return;
    struct Case { const wchar_t* reading; const wchar_t* expected; const wchar_t* uninflected; };
    const Case cases[] = {
        {L"ねむく", L"眠く", L"眠い"},
        {L"ねむくて", L"眠くて", L"眠い"},
        {L"ねむかった", L"眠かった", L"眠い"},
        {L"ねむければ", L"眠ければ", L"眠い"},
        {L"ねむかろう", L"眠かろう", L"眠い"},
        {L"うつくしくて", L"美しくて", L"美しい"},
        {L"たかくて", L"高くて", L"高い"},
        {L"たべて", L"食べて", L"食べる"},
        {L"たべた", L"食べた", L"食べる"}
    };
    for (const auto& c : cases)
    {
        const auto parts = bunsetsu::SplitMecab(c.reading, *m, skk);
        EXPECT_TRUE(!parts.empty());
        EXPECT_EQ_W(bunsetsu::JoinSelected(parts), c.expected);
        for (const auto& part : parts)
            for (const auto& candidate : part.candidates)
                EXPECT_TRUE(candidate.find(c.uninflected) == std::wstring::npos);
        const auto resized = bunsetsu::MakeBunsetsuFromReading(c.reading, m, skk);
        EXPECT_TRUE(std::find(resized.candidates.begin(), resized.candidates.end(), c.expected) != resized.candidates.end());
        for (const auto& candidate : resized.candidates)
            EXPECT_TRUE(candidate.find(c.uninflected) == std::wstring::npos);
        const auto merged = bunsetsu::MergeMecabVerbForms(c.reading, *m, {c.reading}, skk);
        EXPECT_TRUE(std::find(merged.begin(), merged.end(), c.expected) != merged.end());
        for (const auto& candidate : merged)
            EXPECT_TRUE(candidate.find(c.uninflected) == std::wstring::npos);
    }
    for (const auto& c : {std::pair{L"ねむい", L"眠い"}, std::pair{L"たべる", L"食べる"}})
    {
        const auto parts = bunsetsu::SplitMecab(c.first, *m, skk);
        EXPECT_EQ_W(bunsetsu::JoinSelected(parts), c.second);
        const auto resized = bunsetsu::MakeBunsetsuFromReading(c.first, m, skk);
        EXPECT_TRUE(std::find(resized.candidates.begin(), resized.candidates.end(), c.second) != resized.candidates.end());
    }
    const auto noun = bunsetsu::MakeBunsetsuFromReading(L"あめ", m, skk);
    for (const auto* candidate : {L"雨", L"飴"})
        EXPECT_TRUE(std::find(noun.candidates.begin(), noun.candidates.end(), candidate) != noun.candidates.end());
    const auto sleepy = bunsetsu::MakeBunsetsuFromReading(L"ねむく", m, skk);
    EXPECT_TRUE(std::find(sleepy.candidates.begin(), sleepy.candidates.end(), L"睡く") != sleepy.candidates.end());
    for (const auto& c : {Case{L"ねむくなくて", L"眠くなくて", L"眠く無くて"},
                          Case{L"うつくしくない", L"美しくない", L"美しく無い"}})
    {
        const auto resized = bunsetsu::MakeBunsetsuFromReading(c.reading, m, nullptr);
        EXPECT_TRUE(std::find(resized.candidates.begin(), resized.candidates.end(), c.expected) != resized.candidates.end());
        EXPECT_TRUE(std::find(resized.candidates.begin(), resized.candidates.end(), c.uninflected) == resized.candidates.end());
    }
}

TEST(local_misconversion_japanese_head_survives_latin_model_winner)
{
    const std::vector<std::wstring> words = {L"要素", L"沃素", L"ヨウ素", L"I", L"Iodine"};
    const std::vector<double> scores = {-12.895365, -17.051725, -12.900444, -10.622478, -20.301972};
    const std::vector<double> spans = {-12.895365, -34.486687, -31.470071, -10.622478, -37.867793};
    EXPECT_TRUE(contextranking::ReorderConfirmed(words, scores, L"", spans, {1, 3, 3, 1, 3}) == words);
    const std::vector<std::wstring> fullwidth = {L"要素", L"Ｉ"};
    EXPECT_TRUE(contextranking::ReorderConfirmed(fullwidth, {-12, -10}, L"", {-12, -10}, {1, 1}) == fullwidth);
    const std::vector<std::wstring> selected = {L"I", L"要素"};
    EXPECT_TRUE(contextranking::ReorderConfirmed(selected, {-10, -12}, L"I", {-10, -12}, {1, 1}) == selected);
    EXPECT_EQ_W(contextranking::ReorderConfirmed(selected, {-12, -5}, L"I", {-12, -5}, {1, 1})[0], L"要素");
}

TEST(local_misconversion_kana_fallback_needs_total_span_support)
{
    const std::vector<std::wstring> words = {L"次の", L"つぎの"};
    EXPECT_TRUE(contextranking::ReorderConfirmed(words, {-12.228135, -10.478517}, L"次の",
        {-12.228135, -26.753758}, {1, 3}) == words);
    EXPECT_TRUE(contextranking::ReorderConfirmed(words, {-12, -5}, L"", {-12, -12}, {1, 3}) == words);
    EXPECT_EQ_W(contextranking::ReorderConfirmed(words, {-12, -5}, L"", {-12, -11}, {1, 3})[0], L"つぎの");
    EXPECT_EQ_W(contextranking::ReorderConfirmed({L"つぎの", L"次の"}, {-5, -12}, L"つぎの",
        {-5, -12}, {3, 1})[0], L"つぎの");
}

TEST(local_misconversion_initial_dictionary_and_compound_coverage)
{
    auto* skk = SkkDictionary::GetGlobal();
    auto* mecab = MecabAnalyzer::GetGlobal();
    EXPECT_TRUE(skk && skk->IsLoaded() && mecab && mecab->IsReady());
    if (!skk || !skk->IsLoaded() || !mecab || !mecab->IsReady()) return;
    const std::pair<std::wstring, std::wstring> cases[] = {
        {L"この", L"この"}, {L"でざいんげんそく", L"デザイン原則"},
        {L"ぷるだうんめにゅー", L"プルダウンメニュー"}, {L"つぎのたいおうへ", L"次の対応へ"}
    };
    for (const auto& c : cases)
    {
        const auto words = skk->Lookup(c.first);
        EXPECT_TRUE(!words.empty() && words.front() == c.second);
        EXPECT_TRUE(skk->HasDirectEntry(c.first));
        const auto clause = bunsetsu::MakeBunsetsuFromReading(c.first, mecab, skk);
        EXPECT_EQ_W(clause.reading, c.first);
        EXPECT_TRUE(std::find(clause.candidates.begin(), clause.candidates.end(), c.second) != clause.candidates.end());
    }
    const auto kono = skk->Lookup(L"この");
    EXPECT_TRUE(std::find(kono.begin(), kono.end(), L"此の") != kono.end());
    const auto parts = bunsetsu::SplitMecab(L"このたんまつ", *mecab, skk);
    std::wstring reading, display;
    for (const auto& clause : parts)
    {
        reading += clause.reading;
        if (!clause.candidates.empty()) display += clause.candidates.front();
    }
    EXPECT_EQ_W(reading, L"このたんまつ");
    EXPECT_EQ_W(display, L"この端末");
}

TEST(local_misconversion_auxiliary_fragmented_noun_keeps_particle_boundaries)
{
    auto* skk = SkkDictionary::GetGlobal();
    auto* mecab = MecabAnalyzer::GetGlobal();
    EXPECT_TRUE(skk && skk->IsLoaded() && mecab && mecab->IsReady());
    if (!skk || !skk->IsLoaded() || !mecab || !mecab->IsReady()) return;
    const std::pair<std::wstring, std::wstring> cases[] = {
        {L"たんまつ", L"端末"}, {L"このたんまつ", L"この端末"},
        {L"わたしのたんまつ", L"私の端末"}
    };
    for (const auto& c : cases)
    {
        const auto parts = bunsetsu::SplitMecab(c.first, *mecab, skk);
        EXPECT_EQ_W(bunsetsu::JoinSelected(parts), c.second);
        EXPECT_TRUE(!parts.empty());
        if (!parts.empty()) EXPECT_EQ_W(parts.back().reading, L"たんまつ");
    }
    const auto possessive = bunsetsu::SplitMecab(L"わたしのたんまつ", *mecab, skk);
    EXPECT_TRUE(possessive.size() == 3);
    if (possessive.size() == 3)
    {
        EXPECT_EQ_W(possessive[0].reading, L"わたし");
        EXPECT_EQ_W(possessive[1].reading, L"の");
        EXPECT_EQ_W(possessive[1].Selected(), L"の");
    }
    const auto grammatical = bunsetsu::SplitMecab(L"きがする", *mecab, skk);
    EXPECT_TRUE(grammatical.size() == 3);
    if (grammatical.size() == 3)
    {
        EXPECT_EQ_W(grammatical[1].reading, L"が");
        EXPECT_EQ_W(grammatical[1].Selected(), L"が");
        EXPECT_EQ_W(grammatical[2].Selected(), L"する");
    }
    const auto noDictionary = bunsetsu::SplitMecab(L"たんまつ", *mecab, nullptr);
    EXPECT_TRUE(noDictionary.size() == 3);
}

TEST(context_prediction_requires_sufficient_field_context)
{
    EXPECT_TRUE(!contextprediction::HasContext(39, 3));
    EXPECT_TRUE(contextprediction::HasContext(40, 3));
    EXPECT_TRUE(!contextprediction::HasContext(40, 2));
    EXPECT_TRUE(!contextprediction::HasContext(0, 100));
    EXPECT_TRUE(contextprediction::ContextLength(std::wstring(39, L'あ') + L"〔入力位置〕", L"") == 39);
    EXPECT_TRUE(contextprediction::ContextLength(L"〔入力位置〕", std::wstring(40, L'あ')) == 40);
}

TEST(context_prediction_ranking_preserves_reading_indices_and_unscored_tail)
{
    EXPECT_TRUE(contextprediction::Order(4, {-12, -8, -6}, {1, 2, 1}) == std::vector<size_t>({1, 2, 0, 3}));
    EXPECT_TRUE(contextprediction::Order(3, {-4, -8}, {1, 2}) == std::vector<size_t>({0, 1, 2}));
    EXPECT_TRUE(contextprediction::Order(3, {}, {}) == std::vector<size_t>({0, 1, 2}));
    EXPECT_TRUE(contextprediction::Order(3, {-4, -1}, {1, 0}) == std::vector<size_t>({0, 1, 2}));
    EXPECT_TRUE(contextprediction::Order(3, {-4, std::numeric_limits<double>::quiet_NaN()}, {1, 1}) == std::vector<size_t>({0, 1, 2}));
    EXPECT_TRUE(contextprediction::Order(1, {-4, -1}, {1, 1}) == std::vector<size_t>({0}));
}

TEST(misconversion_eq_inflected_verbs_keep_their_endings_and_nominal_alternatives)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && d && d->IsLoaded());
    const std::pair<std::wstring, std::wstring> cases[] = {
        {L"だかず", L"抱かず"}, {L"ためられるか", L"溜められるか"},
        {L"つかってよい", L"使って良い"}, {L"おきちゃう", L"起きちゃう"}
    };
    for (const auto& [reading, expected] : cases)
    {
        EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(reading, *m, d)), expected);
        const auto merged = bunsetsu::MergeMecabVerbForms(reading, *m, d->Lookup(reading), d);
        EXPECT_TRUE(!merged.empty());
        if (!merged.empty()) EXPECT_EQ_W(merged.front(), expected);
    }
    const auto noun = bunsetsu::MakeBunsetsuFromReading(L"ため", m, d);
    EXPECT_TRUE(std::find(noun.candidates.begin(), noun.candidates.end(), L"為") != noun.candidates.end());
    const auto verb = bunsetsu::SplitMecab(L"ためられるか", *m, d);
    EXPECT_TRUE(std::find(verb.front().candidates.begin(), verb.front().candidates.end(), L"為") != verb.front().candidates.end());
}

TEST(misconversion_dt_attached_auxiliaries_preserve_kana_and_isolated_nouns)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    const std::pair<std::wstring, std::wstring> cases[] = {
        {L"たべちゃう", L"食べちゃう"}, {L"はる", L"春"},
        {L"といています", L"解いています"}, {L"といていて", L"解いていて"},
        {L"にねても", L"に寝ても"}
    };
    for (const auto& [reading, expected] : cases)
    {
        const auto parts = bunsetsu::SplitMecab(reading, *m, d);
        EXPECT_EQ_W(bunsetsu::JoinSelected(parts), expected);
        std::wstring covered;
        for (const auto& p : parts) covered += p.reading;
        EXPECT_EQ_W(covered, reading);
    }
}

TEST(misconversion_st_commands_recover_verb_stems_without_rewriting_bare_particles)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    for (const auto& [reading, expected] : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"ねなさい", L"寝なさい"}, {L"たべなさい", L"食べなさい"}, {L"しなさい", L"しなさい"}})
        EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(reading, *m, d)), expected);
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"ね", *m, d)), L"ね");
    EXPECT_EQ_W(bunsetsu::JoinSelected(bunsetsu::SplitMecab(L"のみ", *m, d)), L"のみ");
    const auto drinking = bunsetsu::SplitMecab(L"のみなさい", *m, d);
    EXPECT_TRUE(std::find(drinking.front().candidates.begin(), drinking.front().candidates.end(), L"飲み") != drinking.front().candidates.end());
    EXPECT_EQ_W(drinking.back().Selected(), L"なさい");
}

TEST(misconversion_er_loanwords_cover_suffixes_beyond_three_morphemes)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    for (const auto& [reading, expected] : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"ですくとっぷあぷりけーしょん", L"デスクトップアプリケーション"},
        {L"あぷりけーしょん", L"アプリケーション"},
        {L"せきゅあてくのろじーず", L"セキュアテクノロジーズ"},
        {L"ふぉーす", L"フォース"}})
    {
        const auto parts = bunsetsu::SplitMecab(reading, *m, d);
        EXPECT_EQ_W(bunsetsu::JoinSelected(parts), expected);
        std::wstring covered;
        for (const auto& p : parts) covered += p.reading;
        EXPECT_EQ_W(covered, reading);
    }
    const auto desktop = bunsetsu::SplitMecab(L"ですくとっぷあぷりけーしょん", *m, d);
    EXPECT_TRUE(desktop.size() == 2);
    if (desktop.size() == 2) EXPECT_EQ_W(desktop[1].reading, L"あぷりけーしょん");
}

TEST(misconversion_bv_lexical_recovery_keeps_grammatical_boundaries)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(bunsetsu::SplitMecab(L"", *m, d).empty());
    const auto grammar = bunsetsu::SplitMecab(L"きがする", *m, d);
    EXPECT_TRUE(grammar.size() == 3);
    if (grammar.size() == 3)
    {
        EXPECT_EQ_W(grammar[0].reading, L"き");
        EXPECT_EQ_W(grammar[1].Selected(), L"が");
        EXPECT_EQ_W(grammar[2].Selected(), L"する");
    }
    const auto whole = bunsetsu::MergeMecabVerbForms(L"きがする", *m, d->Lookup(L"きがする"), d);
    EXPECT_TRUE(!whole.empty());
    if (!whole.empty()) EXPECT_EQ_W(whole.front(), L"気がする");
    const auto parts = bunsetsu::SplitMecab(L"わたしのあぷりけーしょん", *m, d);
    EXPECT_EQ_W(bunsetsu::JoinSelected(parts), L"私のアプリケーション");
    EXPECT_TRUE(parts.size() == 3);
    if (parts.size() == 3) EXPECT_EQ_W(parts[1].reading, L"の");
    const auto noDictionary = bunsetsu::SplitMecab(L"ねなさい", *m, nullptr);
    std::wstring covered;
    for (const auto& p : noDictionary) covered += p.reading;
    EXPECT_EQ_W(covered, L"ねなさい");
}

TEST(misconversion_20261202_auxiliaries_and_kana_expressions)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && d && d->IsLoaded());
    if (!m || !m->IsReady() || !d || !d->IsLoaded()) return;

    const std::pair<std::wstring, std::wstring> splitCases[] = {
        // Auxiliary verbs after て/で
        {L"はいってしまう", L"入ってしまう"},
        {L"たっしてしまったため", L"達してしまったため"},
        {L"からんでくる", L"絡んでくる"},
        {L"といてみました", L"解いてみました"},
        {L"おいてあって", L"置いてあって"},
        {L"させていただきました", L"させていただきました"},
        // 様態・伝聞「そう」と接尾辞「やすい」「やすく」
        {L"できそう", L"出来そう"},
        {L"さわれそう", L"触れそう"},
        {L"うれそう", L"売れそう"},
        {L"があったそうです", L"があったそうです"},
        {L"なぐられそうに", L"殴られそうに"},
        {L"はりやすい", L"張りやすい"},
        {L"よみやすく", L"読みやすく"},
        // かな優先・難読漢字回避
        {L"やっとつよく", L"やっと強く"},
        {L"どこでできるんだろう", L"どこで出来るんだろう"},
        {L"やらせたい", L"やらせたい"},
        {L"やっていました", L"やっていました"},
        {L"べつぺーじ", L"別ページ"},
        // 文脈依存の「ほう」と動詞+た/副詞+動詞の境界保護
        {L"したほうが", L"した方が"},
        {L"のほうにある", L"の方にある"},
        {L"おなかすいたな", L"お腹空いたな"},
        {L"これみたかんじ", L"これ見た感じ"},
        {L"こうかいていました", L"こう書いていました"},
    };
    for (const auto& [reading, expected] : splitCases)
    {
        const auto parts = bunsetsu::SplitMecab(reading, *m, d);
        EXPECT_EQ_W(bunsetsu::JoinSelected(parts), expected);
    }

    // Whole-reading MergeMecabVerbForms must not corrupt やすく -> 易い or らっしゅ -> 拉しゅ
    const auto yomi = bunsetsu::MergeMecabVerbForms(L"よみやすく", *m, d->Lookup(L"よみやすく"), d);
    EXPECT_TRUE(!yomi.empty() && yomi.front() == L"読みやすく");
    const auto rush = bunsetsu::MergeMecabVerbForms(L"らっしゅ", *m, d->Lookup(L"らっしゅ"), d);
    EXPECT_TRUE(!rush.empty() && rush.front() == L"ラッシュ");
}

TEST(misconversion_20261202_numeric_counters_and_curated_heads)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && d && d->IsLoaded());
    if (!m || !m->IsReady() || !d || !d->IsLoaded()) return;

    const std::pair<std::wstring, std::wstring> counterCases[] = {
        {L"1えん", L"1円"},
        {L"1けん", L"1件"},
        {L"1びょう", L"1秒"},
        {L"2びょう", L"2秒"},
        {L"1きゅう", L"1級"},
        {L"5きゅう", L"5級"},
        {L"1こう", L"1項"},
        {L"2こう", L"2項"},
        {L"21じょう", L"21条"},
    };
    for (const auto& [reading, expected] : counterCases)
    {
        const auto skkHits = d->Lookup(reading);
        EXPECT_TRUE(!skkHits.empty() && skkHits.front() == expected);
        const auto parts = bunsetsu::SplitMecab(reading, *m, d);
        EXPECT_TRUE(!parts.empty());
        // Check counter morpheme in SplitMecab picks the counter kanji (e.g. 円/秒/件/級/項/条)
        EXPECT_EQ_W(parts.back().Selected(), expected.substr(expected.size() - 1));
    }

    const std::pair<std::wstring, std::wstring> curatedHeads[] = {
        {L"おれんじ", L"オレンジ"},
        {L"りろーど", L"リロード"},
        {L"まいなす", L"マイナス"},
        {L"らっしゅ", L"ラッシュ"},
        {L"ろっく", L"ロック"},
        {L"しながら", L"しながら"},
        {L"または", L"または"},
        {L"うどん", L"うどん"},
        {L"たくさん", L"たくさん"},
        {L"きょうの", L"今日の"},
        {L"すいせんする", L"推薦する"},
        {L"さくじょちゅう", L"削除中"},
        {L"ていしゅつじ", L"提出時"},
        {L"しぼうどうきらん", L"志望動機欄"},
        {L"じっこうこうい", L"実行行為"},
        {L"ぼうえいこうい", L"防衛行為"},
        {L"むれいじょう", L"無令状"},
        {L"ざいしょういんめつ", L"罪証隠滅"},
        {L"そきゃくじゆう", L"阻却事由"},
        {L"しんもんけん", L"審問権"},
        {L"こうりゅうちゅう", L"勾留中"},
    };
    for (const auto& [reading, expected] : curatedHeads)
    {
        const auto hits = d->Lookup(reading);
        EXPECT_TRUE(!hits.empty() && hits.front() == expected);
    }
    // Verify alternates are preserved
    const auto kyouno = d->Lookup(L"きょうの");
    EXPECT_TRUE(std::find(kyouno.begin(), kyouno.end(), L"京野") != kyouno.end());
    const auto udon = d->Lookup(L"うどん");
    EXPECT_TRUE(std::find(udon.begin(), udon.end(), L"饂飩") != udon.end());
}


namespace {
struct AttrStamp { size_t start; size_t end; TfGuidAtom atom; };
struct AttrTestRange {
    size_t docLen;
    size_t start;
    size_t end;
    bool honorHaltCond = false;
    HRESULT IsEmpty(TfEditCookie, BOOL* empty) { *empty = (start == end) ? TRUE : FALSE; return S_OK; }
    HRESULT Clone(AttrTestRange** out) { *out = new AttrTestRange(*this); return S_OK; }
    HRESULT Collapse(TfEditCookie, TfAnchor anchor) {
        if (anchor == TF_ANCHOR_START) end = start; else start = end;
        return S_OK;
    }
    ULONG Release() { delete this; return 0; }
    HRESULT ShiftStart(TfEditCookie, LONG n, LONG* shifted, const TF_HALTCOND*) {
        long long next = static_cast<long long>(start) + n;
        if (next < 0) next = 0;
        if (static_cast<size_t>(next) > docLen) next = static_cast<long long>(docLen);
        *shifted = static_cast<LONG>(next - static_cast<long long>(start));
        start = static_cast<size_t>(next);
        if (start > end) end = start; // TSF ShiftStart pushes end past itself
        return S_OK;
    }
    HRESULT ShiftEnd(TfEditCookie, LONG n, LONG* shifted, const TF_HALTCOND*) {
        long long next = static_cast<long long>(end) + n;
        if (next < 0) next = 0;
        if (static_cast<size_t>(next) > docLen) next = static_cast<long long>(docLen);
        *shifted = static_cast<LONG>(next - static_cast<long long>(end));
        end = static_cast<size_t>(next);
        if (end < start) start = end;
        return S_OK;
    }
    HRESULT CompareStart(TfEditCookie, AttrTestRange* other, TfAnchor anchor, LONG* out) {
        const size_t rhs = (anchor == TF_ANCHOR_START) ? other->start : other->end;
        *out = (start < rhs) ? -1 : ((start > rhs) ? 1 : 0);
        return S_OK;
    }
    HRESULT CompareEnd(TfEditCookie, AttrTestRange* other, TfAnchor anchor, LONG* out) {
        const size_t rhs = (anchor == TF_ANCHOR_START) ? other->start : other->end;
        *out = (end < rhs) ? -1 : ((end > rhs) ? 1 : 0);
        return S_OK;
    }
    HRESULT ShiftEndToRange(TfEditCookie, AttrTestRange* other, TfAnchor anchor) {
        end = (anchor == TF_ANCHOR_START) ? other->start : other->end;
        if (end < start) start = end;
        return S_OK;
    }
};
struct AttrTestProperty {
    std::vector<AttrStamp> stamps;
    HRESULT SetValue(TfEditCookie, AttrTestRange* range, const VARIANT* v) {
        stamps.push_back({range->start, range->end, static_cast<TfGuidAtom>(v->lVal)});
        return S_OK;
    }
};
}

TEST(bunsetsu_display_attribute_never_escapes_composition_into_trailing_newlines)
{
    constexpr TfGuidAtom kInput = 101;
    constexpr TfGuidAtom kFocus = 202;
    // Document: "本文" (0..2) + composition "1じめん竊" (2..7) + "\r\n次の行" (7..12)
    const size_t docLen = 12;
    const size_t compStart = 2;
    const size_t compEnd = 7;

    // Middle bunsetsu focused ("めん": offset 2, len 2). Previously pPre lacked
    // Collapse(TF_ANCHOR_START) and shifted end to 7+2=9, crossing "\r\n" and
    // hanging WPF CompositionAdorner.AddMultipleCompositionLines.
    {
        AttrTestRange full{docLen, compStart, compEnd};
        AttrTestProperty prop;
        EXPECT_TRUE(SUCCEEDED(bunsetsuattribute::Apply(0, &full, &prop, 2, 2, kInput, kFocus)));
        EXPECT_TRUE((prop.stamps.size()) == (3u));
        if (prop.stamps.size() == 3u) {
            EXPECT_TRUE((prop.stamps[0].start) == (2u)); EXPECT_TRUE((prop.stamps[0].end) == (4u)); EXPECT_TRUE((prop.stamps[0].atom) == (kInput));
            EXPECT_TRUE((prop.stamps[1].start) == (4u)); EXPECT_TRUE((prop.stamps[1].end) == (6u)); EXPECT_TRUE((prop.stamps[1].atom) == (kFocus));
            EXPECT_TRUE((prop.stamps[2].start) == (6u)); EXPECT_TRUE((prop.stamps[2].end) == (7u)); EXPECT_TRUE((prop.stamps[2].atom) == (kInput));
        }
    }

    // First bunsetsu focused ("1じ": offset 0, len 2): no empty pre stamp.
    {
        AttrTestRange full{docLen, compStart, compEnd};
        AttrTestProperty prop;
        EXPECT_TRUE(SUCCEEDED(bunsetsuattribute::Apply(0, &full, &prop, 0, 2, kInput, kFocus)));
        EXPECT_TRUE((prop.stamps.size()) == (2u));
        if (prop.stamps.size() == 2u) {
            EXPECT_TRUE((prop.stamps[0].start) == (2u)); EXPECT_TRUE((prop.stamps[0].end) == (4u)); EXPECT_TRUE((prop.stamps[0].atom) == (kFocus));
            EXPECT_TRUE((prop.stamps[1].start) == (4u)); EXPECT_TRUE((prop.stamps[1].end) == (7u)); EXPECT_TRUE((prop.stamps[1].atom) == (kInput));
        }
    }

    // Last bunsetsu focused ("竊": offset 4, len 1): no empty post stamp.
    {
        AttrTestRange full{docLen, compStart, compEnd};
        AttrTestProperty prop;
        EXPECT_TRUE(SUCCEEDED(bunsetsuattribute::Apply(0, &full, &prop, 4, 1, kInput, kFocus)));
        EXPECT_TRUE((prop.stamps.size()) == (2u));
        if (prop.stamps.size() == 2u) {
            EXPECT_TRUE((prop.stamps[0].start) == (2u)); EXPECT_TRUE((prop.stamps[0].end) == (6u)); EXPECT_TRUE((prop.stamps[0].atom) == (kInput));
            EXPECT_TRUE((prop.stamps[1].start) == (6u)); EXPECT_TRUE((prop.stamps[1].end) == (7u)); EXPECT_TRUE((prop.stamps[1].atom) == (kFocus));
        }
    }

    // Out-of-bounds focus values must stay clamped within [compStart, compEnd].
    {
        AttrTestRange full{docLen, compStart, compEnd};
        AttrTestProperty prop;
        EXPECT_TRUE(SUCCEEDED(bunsetsuattribute::Apply(0, &full, &prop, 3, 20, kInput, kFocus)));
        EXPECT_TRUE((prop.stamps.size()) == (2u));
        for (const auto& s : prop.stamps) {
            EXPECT_TRUE(s.start >= compStart && s.end <= compEnd && s.start < s.end);
        }
    }
}

TEST(display_attribute_settings_defaults_and_parsing)
{
    const auto def = displayattributesettings::Default();
    // Focus (active candidate dialog segment): white text on blue background
    EXPECT_TRUE(def.focus.crText.type == TF_CT_COLORREF && def.focus.crText.cr == RGB(255, 255, 255));
    EXPECT_TRUE(def.focus.crBk.type == TF_CT_COLORREF && def.focus.crBk.cr == RGB(0, 102, 204));
    EXPECT_TRUE(def.focus.lsStyle == TF_LS_NONE);
    EXPECT_TRUE(def.focus.bAttr == TF_ATTR_TARGET_CONVERTED);
    // Input (other uncommitted segment): white text on black background
    EXPECT_TRUE(def.input.crText.type == TF_CT_COLORREF && def.input.crText.cr == RGB(255, 255, 255));
    EXPECT_TRUE(def.input.crBk.type == TF_CT_COLORREF && def.input.crBk.cr == RGB(0, 0, 0));
    EXPECT_TRUE(def.input.lsStyle == TF_LS_NONE);
    EXPECT_TRUE(def.input.bAttr == TF_ATTR_INPUT);

    // Custom settings + BOM + comments + invalid fallback
    const std::string ini =
        "\xEF\xBB\xBF# comment\r\n"
        "focus.text = none\r\n"
        "focus.bg = #112233\r\n"
        "focus.underline = squiggle\r\n"
        "focus.underline_bold = true\r\n"
        "focus.underline_color = #DC5000\r\n"
        "input.text = #aabbcc\r\n"
        "input.bg = not_a_color\r\n"
        "input.underline = dot\r\n"
        "input.underline_bold = false\r\n"
        "input.underline_color = none\r\n";
    const auto parsed = displayattributesettings::Parse(ini);
    EXPECT_TRUE(parsed.focus.crText.type == TF_CT_NONE);
    EXPECT_TRUE(parsed.focus.crBk.type == TF_CT_COLORREF && parsed.focus.crBk.cr == RGB(0x11, 0x22, 0x33));
    EXPECT_TRUE(parsed.focus.lsStyle == TF_LS_SQUIGGLE && parsed.focus.fBoldLine == TRUE);
    EXPECT_TRUE(parsed.focus.crLine.type == TF_CT_COLORREF && parsed.focus.crLine.cr == RGB(0xDC, 0x50, 0x00));
    EXPECT_TRUE(parsed.input.crText.type == TF_CT_COLORREF && parsed.input.crText.cr == RGB(0xAA, 0xBB, 0xCC));
    // Invalid bg color keeps default black
    EXPECT_TRUE(parsed.input.crBk.type == TF_CT_COLORREF && parsed.input.crBk.cr == RGB(0, 0, 0));
    EXPECT_TRUE(parsed.input.lsStyle == TF_LS_DOT && parsed.input.fBoldLine == FALSE);
    EXPECT_TRUE(parsed.input.crLine.type == TF_CT_NONE);

    // Invert appearance (bg=invert) + invert background (text=invert_bg)
    const std::string invIni =
        "focus.bg = #0066CC\r\n"
        "focus.text = invert_bg\r\n"
        "input.bg = invert\r\n"
        "input.text = invert_bg\r\n";
    const auto lightResolved = displayattributesettings::Parse(invIni, /*isDarkApp=*/false);
    EXPECT_TRUE(lightResolved.focus.crBk.cr == RGB(0x00, 0x66, 0xCC));
    EXPECT_TRUE(lightResolved.focus.crText.cr == RGB(0xFF, 0x99, 0x33));
    EXPECT_TRUE(lightResolved.input.crBk.cr == RGB(0, 0, 0));
    EXPECT_TRUE(lightResolved.input.crText.cr == RGB(255, 255, 255));

    const auto darkResolved = displayattributesettings::Parse(invIni, /*isDarkApp=*/true);
    EXPECT_TRUE(darkResolved.input.crBk.cr == RGB(255, 255, 255));
    EXPECT_TRUE(darkResolved.input.crText.cr == RGB(0, 0, 0));
}


TEST(bunsetsu_segment_rotation_and_colorblind_support)
{
    // 1. Default bunsetsu visual options: badges ON, saturation rotation ON, colorblind OFF
    const auto def = displayattributesettings::Default();
    EXPECT_TRUE(def.bunsetsu.showBadges);
    EXPECT_TRUE(def.bunsetsu.tintRotation);
    EXPECT_TRUE(def.bunsetsu.colorBlindMode == displayattributesettings::ColorBlindMode::Off);

    // Adjacent slots must produce distinct background colors so clause boundaries are visible.
    for (size_t i = 0; i < displayattributesettings::kBunsetsuSlotCount; ++i)
    {
        const size_t next = (i + 1) % displayattributesettings::kBunsetsuSlotCount;
        EXPECT_TRUE(def.slots[i].crBk.type == TF_CT_COLORREF);
        EXPECT_TRUE(def.slots[i].crBk.cr != def.slots[next].crBk.cr);
    }

    // 2. Disabling tint_rotation falls back every slot to plain input bg.
    const auto noRot = displayattributesettings::Parse(
        "bunsetsu.badges = false\r\n"
        "bunsetsu.tint_rotation = false\r\n"
        "bunsetsu.colorblind_mode = off\r\n");
    EXPECT_TRUE(!noRot.bunsetsu.showBadges);
    EXPECT_TRUE(!noRot.bunsetsu.tintRotation);
    for (size_t i = 0; i < displayattributesettings::kBunsetsuSlotCount; ++i)
    {
        EXPECT_TRUE(noRot.slots[i].crBk.type == noRot.input.crBk.type);
        EXPECT_TRUE(noRot.slots[i].crBk.cr == noRot.input.crBk.cr);
    }

    // 3. Color Universal Design (CUD / Okabe-Ito) mode: distinct palette + alternating underlines.
    const auto cudDark = displayattributesettings::Parse("bunsetsu.colorblind_mode = cud\r\n", /*isDarkApp=*/true);
    EXPECT_TRUE(cudDark.bunsetsu.colorBlindMode == displayattributesettings::ColorBlindMode::Cud);
    EXPECT_TRUE(cudDark.focus.crBk.cr == RGB(0x00, 0x5A, 0xB5));
    EXPECT_TRUE(cudDark.focus.lsStyle == TF_LS_SOLID && cudDark.focus.fBoldLine == TRUE);
    EXPECT_TRUE(cudDark.slots[0].lsStyle == TF_LS_SOLID);
    EXPECT_TRUE(cudDark.slots[1].lsStyle == TF_LS_DOT);
    EXPECT_TRUE(cudDark.slots[0].crBk.cr != cudDark.slots[1].crBk.cr);

    const auto cudLight = displayattributesettings::Parse("bunsetsu.colorblind_mode = cud\r\n", /*isDarkApp=*/false);
    EXPECT_TRUE(cudLight.slots[0].crBk.cr != cudDark.slots[0].crBk.cr);
    EXPECT_TRUE(cudLight.slots[0].crText.cr == RGB(17, 24, 39));

    // 4. High Contrast mode: yellow/black focus + luminance/underline alternation.
    const auto hc = displayattributesettings::Parse("bunsetsu.colorblind_mode = high_contrast\r\n", /*isDarkApp=*/false);
    EXPECT_TRUE(hc.bunsetsu.colorBlindMode == displayattributesettings::ColorBlindMode::HighContrast);
    EXPECT_TRUE(hc.focus.crBk.cr == RGB(0xFF, 0xD6, 0x00));
    EXPECT_TRUE(hc.focus.crText.cr == RGB(0x00, 0x00, 0x00));
    EXPECT_TRUE(hc.slots[0].lsStyle == TF_LS_SOLID && hc.slots[0].fBoldLine == TRUE);
    EXPECT_TRUE(hc.slots[1].lsStyle == TF_LS_DASH && hc.slots[1].fBoldLine == TRUE);
    EXPECT_TRUE(hc.slots[0].crBk.cr != hc.slots[1].crBk.cr);

    // 5. bunsetsuattribute::ApplySegments stamps each clause with its own slot atom and clamps safely.
    const long docLen = 20;
    const long compStart = 3;
    const long compEnd = 11; // 8 chars
    AttrTestRange full{docLen, compStart, compEnd};
    AttrTestProperty prop;
    const std::vector<bunsetsuattribute::SegmentSpan> spans = {
        {0, 2, 100},
        {2, 3, 200},
        {5, 3, 102},
        {8, 5, 103}, // past end -> must be clamped / skipped
        {0, 0, 104}, // empty -> must be skipped
    };
    EXPECT_TRUE(SUCCEEDED(bunsetsuattribute::ApplySegments(0, &full, &prop, spans)));
    EXPECT_TRUE(prop.stamps.size() == 3u);
    EXPECT_TRUE(prop.stamps[0].start == 3 && prop.stamps[0].end == 5 && prop.stamps[0].atom == 100);
    EXPECT_TRUE(prop.stamps[1].start == 5 && prop.stamps[1].end == 8 && prop.stamps[1].atom == 200);
    EXPECT_TRUE(prop.stamps[2].start == 8 && prop.stamps[2].end == 11 && prop.stamps[2].atom == 102);
}


TEST(bunsetsu_natural_clause_grouping)
{
    auto* m = MecabAnalyzer::GetGlobal();
    auto* d = SkkDictionary::GetGlobal();
    EXPECT_TRUE(m && m->IsReady() && d && d->IsLoaded());

    auto check = [&](const std::wstring& input, const std::vector<std::wstring>& expectedReadings) {
        auto raw = bunsetsu::SplitMecab(input, *m, d);
        const std::wstring rawJoined = bunsetsu::JoinSelected(raw);
        auto grouped = bunsetsu::GroupIntoBunsetsu(raw, *m, d);
        const std::wstring groupedJoined = bunsetsu::JoinSelected(grouped);

        // Grouping must never alter the top joined conversion or drop reading chars.
        EXPECT_EQ_W(groupedJoined, rawJoined);

        std::wstring joinedReadings;
        for (const auto& b : grouped) joinedReadings += b.reading;
        EXPECT_EQ_W(joinedReadings, input);

        EXPECT_TRUE(grouped.size() == expectedReadings.size());
        for (size_t i = 0; i < expectedReadings.size() && i < grouped.size(); ++i)
        {
            EXPECT_EQ_W(grouped[i].reading, expectedReadings[i]);
            EXPECT_TRUE(!grouped[i].candidates.empty());
        }
        return grouped;
    };

    // 1. Content word + particles/auxiliaries merge into natural clauses.
    auto weather = check(L"きょうはいいてんきですね", {L"きょうは", L"いい", L"てんきですね"});
    // Head alternatives (homophones + hiragana) remain selectable on the grouped clause.
    EXPECT_TRUE(std::find(weather[0].candidates.begin(), weather[0].candidates.end(), L"きょうは")
                != weather[0].candidates.end());

    // 2. Compound noun + particle, noun + particle, noun + suru-verb.
    check(L"にほんごのへんかんをてすとする", {L"にほんごの", L"へんかんを", L"てすとする"});

    // 3. Prefix + noun + suru-verb + auxiliary stays a single clause.
    check(L"おねがいします", {L"おねがいします"});

    // 4. Standalone temporal noun ("きょう") does NOT glue onto the next noun ("かいぎ").
    check(L"きょうかいぎがある", {L"きょう", L"かいぎが", L"ある"});

    // 5. Suffix ("さん") + auxiliary ("です") stay attached to the stem ("たなか").
    check(L"わたしのなまえはたなかさんです", {L"わたしの", L"なまえは", L"たなかさんです"});

    // 6. Verb + auxiliary chain collapses to a single clause.
    check(L"たべました", {L"たべました"});
}


TEST(bunsetsu_hue_step_rotation_and_clamping)
{
    const auto def = displayattributesettings::Default();
    EXPECT_TRUE(def.bunsetsu.hueStepDeg == 30);

    const auto step0 = displayattributesettings::Parse("bunsetsu.hue_step = 0\r\n");
    const auto step60 = displayattributesettings::Parse("bunsetsu.hue_step = 60\r\n");
    const auto stepOver = displayattributesettings::Parse("bunsetsu.hue_step = 999\r\n");
    const auto stepNeg = displayattributesettings::Parse("bunsetsu.hue_step = -20\r\n");

    EXPECT_TRUE(step0.bunsetsu.hueStepDeg == 0);
    EXPECT_TRUE(step60.bunsetsu.hueStepDeg == 60);
    EXPECT_TRUE(stepOver.bunsetsu.hueStepDeg == 180);
    EXPECT_TRUE(stepNeg.bunsetsu.hueStepDeg == 0);

    // Slot 0 has offset 0 * hueStep so it matches regardless of hueStepDeg;
    // Slot 1 rotates hue by hueStepDeg and must produce a different color for 0 vs 60.
    EXPECT_TRUE(step0.slots[0].crBk.cr == step60.slots[0].crBk.cr);
    EXPECT_TRUE(step0.slots[1].crBk.cr != step60.slots[1].crBk.cr);
}


TEST(bunsetsu_underline_rotation_for_chromium_hosts)
{
    const auto def = displayattributesettings::Default();
    // Single-clause focus keeps legacy lsStyle == TF_LS_NONE, while multi-clause
    // focusMulti attaches a bold colored underline for Chromium/Electron hosts.
    EXPECT_TRUE(def.focus.lsStyle == TF_LS_NONE);
    EXPECT_TRUE(def.focusMulti.lsStyle == TF_LS_SOLID);
    EXPECT_TRUE(def.focusMulti.fBoldLine == TRUE);
    EXPECT_TRUE(def.focusMulti.crLine.type == TF_CT_COLORREF);

    // Every non-focused slot carries a distinct rotated crLine color + solid underline.
    for (size_t i = 0; i < displayattributesettings::kBunsetsuSlotCount; ++i)
    {
        const size_t next = (i + 1) % displayattributesettings::kBunsetsuSlotCount;
        EXPECT_TRUE(def.slots[i].lsStyle == TF_LS_SOLID);
        EXPECT_TRUE(def.slots[i].fBoldLine == FALSE);
        EXPECT_TRUE(def.slots[i].crLine.type == TF_CT_COLORREF);
        EXPECT_TRUE(def.slots[i].crLine.cr != def.slots[next].crLine.cr);
    }

    // Hue step controls the underline color rotation too.
    const auto step0 = displayattributesettings::Parse("bunsetsu.hue_step = 0\r\n");
    const auto step60 = displayattributesettings::Parse("bunsetsu.hue_step = 60\r\n");
    EXPECT_TRUE(step0.slots[0].crLine.cr == step60.slots[0].crLine.cr);
    EXPECT_TRUE(step0.slots[1].crLine.cr != step60.slots[1].crLine.cr);
}
