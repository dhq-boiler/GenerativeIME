#include "bunsetsu.h"
#include "modernranking.h"
#include "skkdictionary.h"
#include "mecabanalyzer.h"
#include "learningstore.h"

#include <algorithm>

namespace
{
    constexpr bool IsHiragana(wchar_t c) { return c >= 0x3040 && c <= 0x309F; }

    // Promote a pure-hiragana reading to katakana. We use this to offer the
    // katakana spelling as a candidate alongside the hiragana surface for
    // 助詞 / 助動詞 / 記号 — typing "は" should let the user pick "ハ" too,
    // not just "は" or "歯". Characters outside the hiragana plane pass
    // through unchanged so mixed input doesn't get mangled.
    std::wstring ToKatakana(const std::wstring& s)
    {
        std::wstring out;
        out.reserve(s.size());
        for (wchar_t c : s)
        {
            if (c >= 0x3041 && c <= 0x3096) out.push_back(c + 0x60);
            else out.push_back(c);
        }
        return out;
    }

    // Splits a verb lemma "食べる" into ("食", "べる"). When the lemma has
    // no leading kanji (e.g. "する"), kanjiPrefix is empty and hiraSuffix
    // is the whole string.
    void SplitLemma(const std::wstring& lemma,
                    std::wstring& kanjiPrefix, std::wstring& hiraSuffix)
    {
        size_t i = 0;
        while (i < lemma.size() && !IsHiragana(lemma[i])) ++i;
        kanjiPrefix = lemma.substr(0, i);
        hiraSuffix = lemma.substr(i);
    }

    // Produces a kanji+hira form for an inflected verb / adjective surface
    // by aligning the lemma against its UniDic reading. This is more reliable
    // than tail-matching against lemma's hira suffix because it handles
    // 連用形 (where the kana ending is empty on 一段 verbs): surface "み"
    // against lemma "見る" / reading "みる" yields "見", which the old
    // tail-match couldn't do.
    //
    // 例:
    //   ("たべ", "食べる", "たべる")  -> "食べ"
    //   ("み",   "見る",   "みる")    -> "見"
    //   ("もえ", "燃える", "もえる")  -> "燃え"
    //   ("おり", "下りる", "おりる")  -> "下り"
    //   ("はし", "走る",   "はしる")  -> "走"
    //
    // Algorithm: peel matching kana suffix off the END of lemma and
    // lemmaReading symmetrically — this isolates the kanji prefix in lemma
    // and the corresponding reading prefix in lemmaReading. Then if surface
    // starts with that reading prefix, we know the prefix part comes from
    // the kanji stem, and the remaining surface kana is the inflection.
    //
    // Bows out (returns surface unchanged) when:
    //   - lemmaReading is empty (UniDic gave us nothing)
    //   - surface doesn't start with the reading prefix (irregular forms
    //     like 促音便 "いっ" against 行く / いく — surface starts with い
    //     which IS in the reading prefix, but only partially; the conjugation
    //     mangled the rest. We handle the partial-prefix case below.)
    std::wstring KanjifyByReading(const std::wstring& surface,
                                  const std::wstring& lemma,
                                  const std::wstring& lemmaReading)
    {
        if (surface.empty() || lemma.empty()) return surface;
        if (lemmaReading.empty())
        {
            // Fall back to the old tail-match heuristic when MeCab didn't
            // give us a reading. Same code as the original implementation.
            std::wstring kanji, hira;
            SplitLemma(lemma, kanji, hira);
            if (kanji.empty()) return surface;
            if (hira.empty()) return kanji;
            size_t maxMatch = (std::min)(surface.size(), hira.size());
            for (size_t n = maxMatch; n >= 1; --n)
            {
                if (surface.compare(surface.size() - n, n, hira, 0, n) == 0)
                    return kanji + surface.substr(surface.size() - n);
            }
            return surface;
        }

        // Strip matching kana tails off lemma and lemmaReading in parallel.
        // For 見る / みる: both end with る — strip one char from each →
        // lemmaStem = "見", readingStem = "み". For 燃える / もえる: both
        // end with る → strip one → "燃え" / "もえ"; then both end with え
        // → strip one → "燃" / "も"; then lemma ends with 燃 (kanji), stop.
        std::wstring lemmaStem = lemma;
        std::wstring readingStem = lemmaReading;
        while (!lemmaStem.empty() && !readingStem.empty() &&
            IsHiragana(lemmaStem.back()) &&
            lemmaStem.back() == readingStem.back())
        {
            lemmaStem.pop_back();
            readingStem.pop_back();
        }
        // If we stripped everything, the lemma was pure kana — nothing to do.
        if (lemmaStem.empty()) return surface;

        // Surface must start with the kanji stem's reading for the alignment
        // to be meaningful. If it does, the rest of surface is inflection
        // kana that stays as-is.
        if (surface.size() >= readingStem.size() &&
            surface.compare(0, readingStem.size(), readingStem) == 0)
        {
            return lemmaStem + surface.substr(readingStem.size());
        }
        return surface;
    }
}

namespace bunsetsu
{
    namespace
    {
        bool IsKanaAuxiliaryCandidate(const MecabMorpheme& m)
        {
            return (m.pos == L"動詞" &&
                    (m.lemma == L"見る" || m.lemma == L"居る" || m.lemma == L"置く" ||
                     m.lemma == L"仕舞う" || m.lemma == L"来る" || m.lemma == L"有る" ||
                     m.lemma == L"頂く" || m.lemma == L"行く")) ||
                   (m.pos == L"形容詞" && m.lemma == L"欲しい");
        }

        bool IsKanaAuxiliaryVerb(const std::vector<MecabMorpheme>& parts, size_t i)
        {
            return i >= 2 &&
                IsKanaAuxiliaryCandidate(parts[i]) &&
                parts[i - 1].pos == L"助詞" &&
                (parts[i - 1].surface == L"て" || parts[i - 1].surface == L"で") &&
                (parts[i - 2].pos == L"動詞" ||
                 (parts[i - 2].pos == L"助動詞" &&
                  (parts[i - 2].lemma == L"せる" || parts[i - 2].lemma == L"させる" ||
                   parts[i - 2].lemma == L"れる" || parts[i - 2].lemma == L"られる")));
        }

        bool IsQuotedSpeechVerb(const std::vector<MecabMorpheme>& parts, size_t i)
        {
            return i >= 2 && parts[i].pos == L"動詞" && parts[i].lemma == L"言う" &&
                parts[i - 1].surface == L"って" && parts[i - 2].pos == L"感動詞";
        }

        bool IsAllDigits(const std::wstring& s)
        {
            return !s.empty() && std::all_of(s.begin(), s.end(), [](wchar_t c) {
                return (c >= L'0' && c <= L'9') || (c >= L'０' && c <= L'９');
            });
        }

        bool IsNumericCounter(const std::vector<MecabMorpheme>& parts, size_t i)
        {
            return i > 0 && parts[i].pos == L"接尾辞" && parts[i].surface == L"つ" &&
                IsAllDigits(parts[i - 1].surface);
        }

        std::wstring PreferredNumericCounterKanji(const std::vector<MecabMorpheme>& parts, size_t i)
        {
            if (i == 0 || !IsAllDigits(parts[i - 1].surface)) return {};
            static constexpr std::pair<std::wstring_view, std::wstring_view> kCounters[] = {
                {L"えん", L"円"}, {L"びょう", L"秒"}, {L"けん", L"件"},
                {L"きゅう", L"級"}, {L"こう", L"項"}, {L"じょう", L"条"},
                {L"かい", L"回"}, {L"にん", L"人"}, {L"ねん", L"年"},
                {L"がつ", L"月"}, {L"にち", L"日"}, {L"じ", L"時"},
                {L"ふん", L"分"}, {L"ぷん", L"分"}, {L"ほん", L"本"},
                {L"ぼん", L"本"}, {L"ぽん", L"本"}, {L"まい", L"枚"},
                {L"だい", L"台"}, {L"こ", L"個"}, {L"ひき", L"匹"},
                {L"びき", L"匹"}, {L"ぴき", L"匹"}, {L"さつ", L"冊"},
                {L"ばん", L"番"}, {L"ごう", L"号"}, {L"めい", L"名"},
                {L"てん", L"点"}, {L"ど", L"度"}, {L"わり", L"割"},
                {L"ばい", L"倍"}, {L"しゅう", L"週"}, {L"かげつ", L"か月"},
            };
            for (const auto& [reading, kanji] : kCounters)
                if (parts[i].surface == reading) return std::wstring(kanji);
            return {};
        }

        bool IsKanaEvidentialSou(const std::vector<MecabMorpheme>& parts, size_t i)
        {
            if (i == 0 || parts[i].pos != L"名詞" ||
                parts[i].surface != L"そう" || parts[i].lemma != L"そう") return false;
            const auto& prev = parts[i - 1].pos;
            return prev == L"動詞" || prev == L"形容詞" || prev == L"助動詞";
        }

        bool IsKanaFormalTame(const std::vector<MecabMorpheme>& parts, size_t i)
        {
            if (i == 0 || parts[i].pos != L"名詞" ||
                parts[i].surface != L"ため" || parts[i].lemma != L"為") return false;
            const auto& prev = parts[i - 1].pos;
            return prev == L"動詞" || prev == L"形容詞" || prev == L"助動詞" || prev == L"連体詞";
        }

        bool IsContextualHou(const std::vector<MecabMorpheme>& parts, size_t i)
        {
            if (i == 0 || parts[i].surface != L"ほう" || parts[i].lemma != L"方") return false;
            const auto& prev = parts[i - 1];
            return (prev.pos == L"助詞" && prev.surface == L"の") ||
                prev.pos == L"助動詞" || prev.pos == L"動詞" ||
                prev.pos == L"形容詞" || prev.pos == L"連体詞";
        }

        std::vector<MecabMorpheme> AnalyzeForConversion(const std::wstring& reading,
            const MecabAnalyzer& analyzer, const SkkDictionary* dictionary)
        {
            auto parts = analyzer.Analyze(reading);
            if (!dictionary || !dictionary->IsLoaded()) return parts;
            for (size_t i = 0; i + 2 < parts.size(); ++i)
            {
                if (parts[i].pos != L"感動詞" || parts[i + 1].surface != L"って" ||
                    (parts[i + 2].lemma != L"無い" && parts[i + 2].cType != L"助動詞-ナイ")) continue;
                const auto joined = parts[i].surface + parts[i + 1].surface;
                if (!dictionary->HasDirectEntry(joined)) continue;
                const auto candidates = dictionary->Lookup(joined);
                if (candidates.empty()) continue;
                auto restored = analyzer.Analyze(candidates.front());
                // A quotation such as はいって言った must not become 入って.
                // Require a dictionary-backed connective followed by negation.
                if (restored.size() != 2 || restored[0].pos != L"動詞" ||
                    restored[1].surface != L"て" || restored[0].pronunciation + restored[1].pronunciation != joined)
                    continue;
                for (auto& m : restored) m.surface = m.pronunciation;
                parts[i] = std::move(restored[0]);
                parts[i + 1] = std::move(restored[1]);
            }
            for (size_t i = 0; i + 2 < parts.size(); ++i)
            {
                const bool followingAux =
                    IsKanaAuxiliaryCandidate(parts[i + 2]) &&
                    parts[i + 1].pos == L"助詞" &&
                    (parts[i + 1].surface == L"て" || parts[i + 1].surface == L"で");
                if (!followingAux || IsKanaAuxiliaryVerb(parts, i)) continue;
                const auto joined = parts[i].surface + parts[i + 1].surface;
                if (!dictionary->HasDirectEntry(joined)) continue;
                const auto candidates = dictionary->Lookup(joined);
                if (candidates.empty()) continue;
                // The noun 得手 cannot supply the verb stem in 得ている.
                const bool getVerb = joined == L"えて" && parts[i].pos == L"感動詞" &&
                    parts[i + 2].lemma == L"居る";
                auto restored = analyzer.Analyze(getVerb ? L"得て" : candidates.front());
                // Merging the connective into a noun loses the following
                // auxiliary's grammatical context; keep its verb identity.
                if (restored.size() != 2 || restored[0].pos != L"動詞" ||
                    restored[1].pos != L"助詞" || restored[1].surface != parts[i + 1].surface ||
                    restored[0].pronunciation != parts[i].surface ||
                    restored[1].pronunciation != parts[i + 1].surface) continue;
                restored[0].surface = parts[i].surface;
                parts[i] = std::move(restored[0]);
            }
            return parts;
        }
    }

    std::vector<Bunsetsu> SplitGreedy(const std::wstring& reading, const SkkDictionary& dict)
    {
        std::vector<Bunsetsu> result;
        size_t pos = 0;
        while (pos < reading.size())
        {
            auto match = dict.FindLongestPrefix(reading, pos);
            if (match.length > 0)
            {
                Bunsetsu b;
                b.reading = reading.substr(pos, match.length);
                b.candidates = std::move(match.candidates);
                // Fallback: SKK entries shouldn't be empty, but if a malformed
                // dictionary line slipped through Load we keep the literal kana
                // so JoinSelected never crashes on an empty candidates vector.
                if (b.candidates.empty()) b.candidates.push_back(b.reading);
                result.push_back(std::move(b));
                pos += match.length;
            }
            else
            {
                // No dictionary entry covers this position. Consume one char as
                // a literal-hiragana bunsetsu so we still produce a valid split.
                Bunsetsu b;
                b.reading = reading.substr(pos, 1);
                b.candidates = {b.reading};
                result.push_back(std::move(b));
                pos += 1;
            }
        }
        return result;
    }

    std::wstring JoinSelected(const std::vector<Bunsetsu>& parts)
    {
        std::wstring out;
        out.reserve(parts.size() * 4);
        for (const auto& b : parts) out += b.Selected();
        return out;
    }

    bool AnyHit(const std::vector<Bunsetsu>& parts)
    {
        for (const auto& b : parts)
        {
            // A "hit" means the chosen rendering differs from the raw kana —
            // either a kanji, a multi-candidate entry, or just a one-candidate
            // entry whose text differs from the reading (e.g. "を" -> "を" is
            // not a hit, but "ぱそこん" -> "パソコン" is).
            if (b.Selected() != b.reading) return true;
            if (b.candidates.size() > 1) return true;
        }
        return false;
    }

    namespace
    {
        // Auxiliary morphemes whose SKK top / MeCab lemma is a homophonic
        // kanji (ない→無い, ます→鱒, じゃ→邪, なかっ→無かっ, なく→無く, …)
        // that shadows the productive auxiliary the user typed. Both the
        // isParticle branch (promoteSkkTop) and the isInflected branch
        // (KanjifyByReading) must consult this list — a morpheme flagged
        // 助動詞 by MeCab lands in isParticle, one flagged 形容詞 lands in
        // isInflected, and 「ない」/「なかっ」 in particular appear in BOTH
        // depending on whether they follow a verb (助動詞) or an い-adjective
        // く-form (形容詞). Extracted from the two branch-local copies on
        // 2026-07-03 to keep them from drifting apart.
        bool IsShadowedAuxiliary(const std::wstring& surface)
        {
            static constexpr std::wstring_view kList[] = {
                L"ない", L"ます", L"です", L"だっ", L"でし",
                L"まし", L"ませ", L"だろ",
                L"じゃ", L"なかっ", L"なく",
                // 2026-07-07 (conjugation-gap sweep): five more auxiliaries whose
                // SKK top passes ReadsAs and hijacked the promoteSkkTop path —
                // confirmed live via SplitMecab probes:
                //   たら→鱈 (沸い鱈), たい→炊い (食べ炊い), なら→奈良 (行く奈良),
                //   まい→舞い (する舞い), たく→宅 (食べ宅), ましょう→魔性
                //   (食べ魔性).
                // Checked-and-clean at the same time (no entry / ReadsAs fails):
                // だら, たり, だり, べき, らしい, でしょう, たかっ, たけれ, みたい.
                L"たら", L"たい", L"なら", L"まい", L"たく", L"ましょう",
                // 2026-07-13 (bad_candidates.log T11:15:43 / T11:19:06):
                // する 系 inflected surfaces whose modernranking kTable entry
                // hijacks the isInflected → move-only promotion. Both actually
                // appear in kTable: した→下 (277x), しろ→白 (181x). The
                // isInflected branch KanjifyByReading emits kana surface for
                // 為る lemma, then move-only promotion pulls 下/白 up because
                // SKK-JISYO.L lists them in the candidate slot. Shadow them.
                L"した", L"しろ",
            };
            for (const auto& a : kList)
                if (surface == a) return true;
            return false;
        }

        // Archaic short-verb kanji lemmas UniDic-Lite hands us for する/いる/
        // ある/なる — 為る/居る/有る/成る are dictionary-correct but modern
        // writing uses the kana surface almost exclusively. Shared by
        // SplitMecab's verb branch, MergeMecabVerbForms, and
        // MakeBunsetsuFromReading so the three joined-form builders agree —
        // MergeMecabVerbForms lacking this guard is how「さーびすざんぎょう」
        // got a top candidate of「さーびっ為ざんぎょう」(misconversion log
        // 2026-07-06: the す morpheme stitched to 為 ahead of the loanword
        // dict's サービス残業).
        bool IsArchaicShortVerbLemma(const std::wstring& lemma)
        {
            return lemma == L"為る" || lemma == L"居る" ||
                lemma == L"有る" || lemma == L"成る" || lemma == L"為さる" ||
                lemma == L"遣る";
        }

        bool IsKanaFunctionWord(const MecabMorpheme& m)
        {
            if (m.pos == L"連体詞")
                return m.surface == L"この" || m.surface == L"その" ||
                    m.surface == L"あの" || m.surface == L"どの" || m.surface == L"いわゆる";
            if (m.pos == L"代名詞")
                return m.surface == L"これ" || m.surface == L"それ" ||
                    m.surface == L"あれ" || m.surface == L"どれ" ||
                    m.surface == L"ここ" || m.surface == L"そこ" ||
                    m.surface == L"あそこ" || m.surface == L"どこ";
            if (m.pos == L"形状詞")
                return m.surface == L"こんな" || m.surface == L"そんな" ||
                    m.surface == L"あんな" || m.surface == L"どんな" ||
                    m.surface == L"そう";
            if (m.pos == L"副詞" &&
                ((m.surface == L"やっと" && m.lemma == L"漸と") ||
                 m.surface == L"こう" || m.surface == L"そう" ||
                 m.surface == L"ああ" || m.surface == L"どう"))
                return true;
            if (m.pos == L"接尾辞" && m.lemma == L"易い")
                return true;
            return m.pos == L"接続詞" && m.surface == L"また";
        }

        void AppendRenyouCandidates(const std::wstring& reading,
                                    const MecabAnalyzer& analyzer,
                                    const SkkDictionary* skk,
                                    std::vector<std::wstring>& candidates);

        std::wstring PreferredInflectedForm(const MecabMorpheme& morpheme,
                                            const MecabAnalyzer& analyzer,
                                            const SkkDictionary* skk)
        {
            if (morpheme.surface.size() < 2 || IsShadowedAuxiliary(morpheme.surface)) return {};
            const auto preferred = modernranking::GetPreferred(morpheme.surface);
            if (preferred.empty()) return {};
            const auto parsed = analyzer.Analyze(preferred);
            // A dictionary homophone can be a noun even when it already
            // occurs in the candidate list (ため/為, だか/高).
            if (parsed.size() != 1 || parsed[0].surface != preferred ||
                parsed[0].pos != morpheme.pos || parsed[0].cType.empty() ||
                !ReadsAs(preferred, morpheme.surface, analyzer))
            {
                // A valid stem such as 起き is also tagged as a noun in
                // isolation. Verify its verb paradigm instead of discarding it.
                std::vector<std::wstring> stems;
                AppendRenyouCandidates(morpheme.surface, analyzer, skk, stems);
                if (std::find(stems.begin(), stems.end(), preferred) == stems.end())
                {
                    const auto terminal = analyzer.Analyze(preferred + L"る");
                    if (terminal.size() != 1 || terminal[0].pos != L"動詞" ||
                        terminal[0].cType.find(L"一段") == std::wstring::npos ||
                        !ReadsAs(preferred + L"る", morpheme.surface + L"る", analyzer)) return {};
                }
            }
            return preferred;
        }

        // UniDic flags 感動詞 / フィラー like「ん」/「う」/「ま」 with lemmas
        // 「んー」/「うう」/「まー」— a phonetic-stretched version of the
        // surface that the user never typed and never wants promoted. True
        // when the lemma is pure kana (plus 長音記号 ー), longer than the
        // surface, and contains the surface — that pattern catches exactly
        // those filler stretches without touching legitimate noun lemmas
        // (which contain kanji). ー is U+30FC, outside the hiragana plane,
        // so it has to be allowlisted explicitly or「ん→んー」slips through.
        bool LemmaIsStretchedFiller(const std::wstring& lemma,
                                    const std::wstring& surface)
        {
            if (lemma.empty()) return false;
            for (wchar_t c : lemma)
            {
                if ((c < 0x3041 || c > 0x309F) && c != L'ー') return false;
            }
            return lemma.size() > surface.size() &&
                lemma.find(surface) != std::wstring::npos;
        }

        bool LemmaRewritesKana(const std::wstring& lemma, const std::wstring& surface)
        {
            auto kanaReading = [](std::wstring text) {
                for (auto& c : text)
                {
                    if (c >= 0x30A1 && c <= 0x30F6) c -= 0x60;
                    else if (!IsHiragana(c) && c != L'ー') return std::wstring{};
                }
                return text;
            };
            const auto lemmaKana = kanaReading(lemma);
            const auto surfaceKana = kanaReading(surface);
            // UniDic's canonical kana (みてぇ -> みたい) changes the typed
            // expression; model likelihood cannot establish user intent.
            return !lemmaKana.empty() && !surfaceKana.empty() && lemmaKana != surfaceKana;
        }

        void AppendRenyouCandidates(const std::wstring& reading,
                                    const MecabAnalyzer& analyzer,
                                    const SkkDictionary* skk,
                                    std::vector<std::wstring>& candidates)
        {
            if (!skk || !skk->IsLoaded() || reading.empty()) return;
            auto append = [&](const std::wstring& stemReading, wchar_t code,
                              const std::wstring& terminal, const std::wstring& tail,
                              bool ichidan) {
                for (const auto& stem : skk->LookupOkuri(stemReading, code))
                {
                    const auto form = stem + terminal;
                    const auto parts = analyzer.Analyze(form);
                    // SKK's consonant codes also cover adjectives and irregular
                    // stems; blindly attaching an i-row ending invents words.
                    if (parts.size() != 1 || parts[0].surface != form ||
                        parts[0].pos != L"動詞" || IsArchaicShortVerbLemma(parts[0].lemma)) continue;
                    const auto& type = parts[0].cType;
                    if (ichidan ? (type.find(L"一段") == std::wstring::npos)
                                : (!type.starts_with(L"五段"))) continue;
                    const auto candidate = stem + tail;
                    if (!ReadsAs(candidate, reading, analyzer)) continue;
                    if (std::find(candidates.begin(), candidates.end(), candidate) == candidates.end())
                        candidates.push_back(candidate);
                }
            };
            const std::wstring renyou = L"いきぎしちにびみり";
            const std::wstring terminal = L"うくぐすつぬぶむる";
            const std::wstring codes = L"wkgstnbmr";
            const auto index = renyou.find(reading.back());
            if (index != std::wstring::npos && reading.size() > 1)
                append(reading.substr(0, reading.size() - 1), codes[index],
                       terminal.substr(index, 1), reading.substr(reading.size() - 1), false);
            append(reading, L'r', L"る", L"", true);
        }

        // Greedy left-to-right pass: merge adjacent MeCab morphemes when their
        // joined reading has a whole-word SKK entry. Fixes UniDic-Lite over-
        // fragmentation on common compound nouns and short verbs that UniDic
        // shreds into 1-char pieces:
        //   がく + せい     -> がくせい (SKK: 学生/学制/楽聖)
        //   は + る         -> はる (SKK: 春/治/晴/…)
        //   ちゅう + がくせい -> ちゅうがくせい (SKK: 中学生)
        // Merged morpheme is tagged 名詞 with lemma == surface so the noun path
        // skips lemma promotion and lets SKK Lookup drive candidates.
        std::vector<MecabMorpheme> MergeAdjacentBySkk(
            std::vector<MecabMorpheme> in,
            const SkkDictionary* skk, const MecabAnalyzer& analyzer)
        {
            if (!skk || !skk->IsLoaded() || in.size() < 2) return in;
            std::vector<MecabMorpheme> out;
            out.reserve(in.size());
            std::vector<size_t> coverage(in.size() + 1), loanwordEnd(in.size(), 0);
            std::vector<bool> auxiliaryVerb(in.size()), quotedSpeech(in.size());
            for (size_t i = 0; i < in.size(); ++i)
            {
                auxiliaryVerb[i] = IsKanaAuxiliaryVerb(in, i);
                quotedSpeech[i] = IsQuotedSpeechVerb(in, i);
            }
            for (size_t i = in.size(); i-- > 0;)
            {
                coverage[i] = coverage[i + 1];
                std::wstring joined;
                for (size_t j = i; j < in.size() && j < i + 16; ++j)
                {
                    // A loanword spelling such as テイル must not consume a
                    // connective followed by a recognized auxiliary verb.
                    if (auxiliaryVerb[j]) break;
                    // A negative ending followed by と is not the loanword ナイト.
                    if (j > 0 && in[j].cType == L"助動詞-ナイ" && in[j].surface == L"ない" &&
                        j + 1 < in.size() && in[j + 1].pos == L"助詞" && in[j + 1].surface == L"と" &&
                        (in[j - 1].pos == L"動詞" || in[j - 1].pos == L"助動詞")) break;
                    joined += in[j].surface;
                    if (joined.size() > 48) break;
                    if (!skk->HasDirectEntry(joined)) continue;
                    const auto hits = skk->Lookup(joined);
                    if (hits.empty() || hits.front() != ToKatakana(joined) || hits.front() == joined) continue;
                    const auto score = joined.size() + coverage[j + 1];
                    // Longest-first alone consumes アプリ from the following
                    // アプリケーション. Compare coverage of the suffix as well.
                    if (score > coverage[i] || (score == coverage[i] && j + 1 > loanwordEnd[i]))
                    {
                        coverage[i] = score;
                        loanwordEnd[i] = j + 1;
                    }
                }
            }
            for (size_t i = 0; i < in.size();)
            {
                size_t lexicalEnd = loanwordEnd[i] > i + 1 ? loanwordEnd[i] : i;
                std::wstring lexicalReading, joined;
                if (lexicalEnd > i)
                    for (size_t j = i; j < lexicalEnd; ++j) lexicalReading += in[j].surface;
                for (size_t j = i; lexicalEnd == i && j < in.size() && j < i + 2; ++j)
                {
                    joined += in[j].surface;
                    if (j == i || !skk->HasDirectEntry(joined)) continue;
                    const auto hits = skk->Lookup(joined);
                    if (hits.empty()) continue;
                    bool connectiveVerb = false;
                    if (j == i + 1 && (in[j].surface == L"て" || in[j].surface == L"で"))
                    {
                        const auto parsed = analyzer.Analyze(hits.front());
                        connectiveVerb = parsed.size() >= 2 && parsed.front().pos == L"動詞" &&
                            parsed.back().surface == in[j].surface &&
                            ReadsAs(hits.front(), joined, analyzer);
                    }
                    // Unrestricted particle merging would turn 気がする into
                    // 飢餓する. Require a complete lexical spelling instead.
                    if (connectiveVerb && !auxiliaryVerb[i] && (j + 1 == in.size() || !auxiliaryVerb[j + 1]))
                    {
                        lexicalEnd = j + 1;
                        lexicalReading = joined;
                    }
                }
                if (lexicalEnd > i)
                {
                    MecabMorpheme merged;
                    merged.surface = merged.lemma = merged.lemmaReading = merged.pronunciation = lexicalReading;
                    merged.pos = L"名詞";
                    out.push_back(std::move(merged));
                    i = lexicalEnd;
                    continue;
                }
                auto tryMake = [&](size_t span) -> bool
                {
                    if (i + span > in.size()) return false;
                    // A noun entry for みた would erase the preceding verb's
                    // auxiliary context and promote 三田 or 見た.
                    if (std::any_of(auxiliaryVerb.begin() + i, auxiliaryVerb.begin() + i + span,
                            [](bool auxiliary) { return auxiliary; }) || quotedSpeech[i]) return false;
                    // Never merge across a 助詞 or 記号 boundary — those are
                    // grammatical joints, not compound stems. Otherwise
                    // "き(名詞)+が(助詞)+する(動詞)" collapses to "きが(名詞)"
                    // just because SKK has "きが /飢餓/", and the top-candidate
                    // path then serves "違う飢餓為る" instead of "違う気がする".
                    //
                    // 助動詞 boundary was blanket-forbidden until 2026-07-03,
                    // but that trapped every 音便 past-tense form: UniDic-Lite
                    // splits しんだ as [しん名詞 + だ助動詞], かった as
                    // [かっ動詞 + た助動詞], and refused to reassemble them
                    // even when SKK-JISYO.godan has the direct entry
                    // (しんだ /死んだ/, かった /買った/勝った/). Narrow relief:
                    // when the tail morpheme is one of the past-tense / te-form
                    // auxiliaries (た/だ/て/で/たら/だら/たり/だり) AND the
                    // joined reading is a direct SKK entry (not okuri-ari
                    // flatten-through), merge is safe — those entries were
                    // hand-curated for exactly this shape.
                    static constexpr std::wstring_view kMergableAux[] = {
                        L"た", L"だ", L"て", L"で", L"たら", L"だら", L"たり", L"だり",
                    };
                    // UniDic can interpret a noun's geminate prefix as a
                    // verbal suffix and its remainder as a particle. Permit
                    // recovery only with a direct, reading-matched noun entry.
                    bool recoverNoun = false;
                    if (span == 2 && in[i].pos == L"接尾辞" &&
                        in[i].surface.ends_with(L"っ") && in[i + 1].pos == L"助詞")
                    {
                        const auto reading = in[i].surface + in[i + 1].surface;
                        if (skk->HasDirectEntry(reading))
                            for (const auto& candidate : skk->Lookup(reading))
                            {
                                const auto parsed = analyzer.Analyze(candidate);
                                if (parsed.size() == 1 && parsed[0].pos == L"名詞" &&
                                    bunsetsu::ReadsAs(candidate, reading, analyzer))
                                { recoverNoun = true; break; }
                            }
                    }
                    // A noun can be misread as auxiliary + nominalizing ん +
                    // auxiliary (たんまつ). Restrict recovery to a word boundary
                    // and a single-noun dictionary head; blanket auxiliary
                    // merging would swallow real verb and particle boundaries.
                    if (span == 3 && in[i].pos == L"助動詞" &&
                        in[i + 1].pos == L"助詞" && in[i + 1].surface == L"ん" &&
                        in[i + 2].pos == L"助動詞" &&
                        (out.empty() || out.back().pos == L"連体詞" || out.back().pos == L"助詞"))
                    {
                        const auto reading = in[i].surface + in[i + 1].surface + in[i + 2].surface;
                        const auto candidates = skk->Lookup(reading);
                        if (skk->HasDirectEntry(reading) && !candidates.empty())
                        {
                            const auto parsed = analyzer.Analyze(candidates.front());
                            recoverNoun = parsed.size() == 1 && parsed[0].pos == L"名詞" &&
                                bunsetsu::ReadsAs(candidates.front(), reading, analyzer);
                        }
                    }
                    for (size_t k = 0; k < span; ++k)
                    {
                        const auto& p = in[i + k].pos;
                        if ((p == L"助詞" && !recoverNoun) || p == L"記号") return false;
                        if (p == L"助動詞" && !recoverNoun)
                        {
                            bool isTailAux = (k + 1 == span);
                            bool inList = false;
                            if (isTailAux)
                            {
                                for (const auto& a : kMergableAux)
                                    if (in[i + k].surface == a)
                                    {
                                        inList = true;
                                        break;
                                    }
                            }
                            if (!isTailAux || !inList) return false;
                        }
                    }
                    std::wstring joined;
                    for (size_t k = 0; k < span; ++k) joined += in[i + k].surface;
                    if (!skk->HasBaseEntry(joined)) return false;
                    // For the 助動詞 relief branch, require a direct dict
                    // entry (guards against okuri-ari flatten-through
                    // synthesizing bogus past-tense forms).
                    bool hasAux = false;
                    for (size_t k = 0; k < span; ++k)
                        if (in[i + k].pos == L"助動詞")
                        {
                            hasAux = true;
                            break;
                        }
                    if (hasAux && !skk->HasDirectEntry(joined)) return false;
                    // Noun homophones such as 下 must not erase the verb's
                    // grammatical identity in し + た.
                    if (hasAux && in[i].pos == L"動詞" &&
                        IsArchaicShortVerbLemma(in[i].lemma)) return false;
                    // Proper-noun / noun homophones (吹田 for すい+た, 三田 for み+た)
                    // must not swallow a verb + past-tense auxiliary.
                    if (hasAux && in[i].pos == L"動詞")
                    {
                        const auto hits = skk->Lookup(joined);
                        if (!hits.empty())
                        {
                            const auto parsedTop = analyzer.Analyze(hits.front());
                            if (parsedTop.size() == 1 && parsedTop[0].pos == L"名詞")
                                return false;
                        }
                    }
                    // Do not merge adverb + verb into a noun when the verb is
                    // immediately followed by a connective particle (て/で) or verbal
                    // auxiliary (e.g. こう+かい+て -> 公開+て).
                    if (!hasAux && in[i].pos == L"副詞" && in[i + span - 1].pos == L"動詞" && i + span < in.size())
                    {
                        const auto& next = in[i + span];
                        if ((next.pos == L"助詞" && (next.surface == L"て" || next.surface == L"で")) ||
                            next.pos == L"助動詞")
                            return false;
                    }
                    MecabMorpheme merged;
                    merged.surface = joined;
                    merged.lemma = joined;
                    merged.lemmaReading = joined;
                    merged.pronunciation = joined;
                    merged.pos = L"名詞";
                    out.push_back(std::move(merged));
                    i += span;
                    return true;
                };
                // Prefer the longer merge — triple first, then pair.
                if (tryMake(3)) continue;
                if (tryMake(2)) continue;
                out.push_back(std::move(in[i]));
                ++i;
            }
            return out;
        }
    }

    std::vector<Bunsetsu> SplitMecab(const std::wstring& reading,
                                     const MecabAnalyzer& analyzer,
                                     const SkkDictionary* skk)
    {
        std::vector<Bunsetsu> result;
        auto morphemes = AnalyzeForConversion(reading, analyzer, skk);
        if (morphemes.empty()) return result;
        morphemes = MergeAdjacentBySkk(std::move(morphemes), skk, analyzer);

        if (morphemes.size() > 1)
        {
            std::vector<std::wstring> renyou;
            AppendRenyouCandidates(reading, analyzer, skk, renyou);
            if (!renyou.empty())
                return {MakeBunsetsuFromReading(reading, &analyzer, skk)};
        }

        for (size_t morphIndex = 0; morphIndex < morphemes.size(); ++morphIndex)
        {
            const auto& m = morphemes[morphIndex];
            Bunsetsu b;
            b.reading = m.surface;

            const bool literalLatin = !m.surface.empty() &&
                std::all_of(m.surface.begin(), m.surface.end(), [](wchar_t c) {
                    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
                }) && std::any_of(reading.begin(), reading.end(), [](wchar_t c) { return c > 0x7f; });
            // A trailing unfinished consonant or laughter w is not an
            // explicit request to expand an isolated SKK abbreviation.
            if (literalLatin)
            {
                b.candidates = {m.surface};
                result.push_back(std::move(b));
                continue;
            }

            // Particles & auxiliaries: keep as the literal kana the user typed.
            // UniDic's lemma for 助詞/助動詞 IS the kana surface, so this is
            // technically a no-op for those — but we make the intent explicit
            // here so a future POS class doesn't accidentally kanji-substitute
            // a particle.
            const bool isParticle =
                m.pos == L"助詞" || m.pos == L"助動詞" || m.pos == L"記号";
            // Verbs and adjectives get the KanjifyByReading stitch treatment.
            //
            // For verbs, UniDic returns dictionary basic form as the lemma —
            // "し" (連用形) -> "為る" — which is a kanji nobody actually uses
            // in modern writing, and worse, sticking it in place of the surface
            // changes the inflection the user typed ("したひと" -> "為るた人").
            // Surface keeps "した".
            //
            // Adjectives went through the noun branch until 2026-07-02 based on
            // "adjective inflection is rare in everyday writing" - but that was
            // wrong. User report: くわしく / 詳しく / わずらわしく / 恥ずかしく
            // etc. are 連用形 (く-form) and appear all the time. The 終止形
            // lemma (詳しい / 煩わしい) doesn't stitch to the 連用形 the user
            // typed. Same treatment as verbs: KanjifyByReading peels matching
            // kana tails off (lemma / lemmaReading) to isolate the kanji stem,
            // then rebuilds with the surface's kana ending. Works for all
            // regular い-adjectives because their lemma ends in い, reading
            // ends in い, both strip cleanly.
            const bool isInflected = m.pos == L"動詞" || m.pos == L"形容詞";
            const bool trialMiru = IsKanaAuxiliaryVerb(morphemes, morphIndex);

            if (isParticle)
            {
                // 助詞 / 助動詞 / 記号: hiragana surface first, then the
                // katakana version, then SKK kanji homophones at the tail
                // (歯 / 葉 / 羽 for "は"). The kana stays at the head so a
                // bare-Enter on "は" never silently picks "歯", but the
                // homophones are reachable with ↓ for the user who actually
                // means them.
                //
                // Exception (2026-07-02 fix): UniDic-Lite occasionally mislabels
                // a semantic noun as 助動詞 when the reading is ambiguous with
                // a verb suffix — 「はる」→ 助動詞 lemma「はる」, where the
                // user almost always wants 春. When pos == 助動詞 AND surface
                // is 2+ chars AND SKK's top for the surface reads back cleanly
                // as the surface via MeCab, promote SKK top over the kana.
                // Single-char 助詞 (は/を/に) is untouched. The ReadsAs filter
                // rejects okuri-ari-synthesized tops (「ですg /出過/」flattens
                // as SKK top「出過」whose MeCab reading is しゅつか, not です),
                // so most okuri-only shadow candidates are filtered out.
                //
                // Regression (2026-07-03 fix, BUG-5/6): 「ない」「ます」「です」
                // are high-confidence auxiliaries whose 訓読み-kanji form (無い/
                // 鱒/出す/…) IS the SKK top and DOES pass ReadsAs — so the
                // 2026-07-02 promotion path shipped 「食べ無い」「食べ鱒」as
                // real regressions on the most common inflections in Japanese.
                // A hard deny-list is the surgical fix: these tokens are never
                // what a modern IME user wants at bare-Enter — 鱒 as the trout
                // fish, 無い as the archaic literary negative, etc. are still
                // reachable via the fallback hits below, just not at the head.
                b.candidates = {m.surface};
                if (m.surface == L"き" && morphIndex + 2 < morphemes.size() &&
                    morphemes[morphIndex + 1].surface == L"が" &&
                    morphemes[morphIndex + 2].lemma == L"為る")
                    b.candidates.insert(b.candidates.begin(), L"気");
                auto kata = ToKatakana(m.surface);
                if (kata != m.surface)
                    b.candidates.push_back(std::move(kata));
                if (skk && skk->IsLoaded())
                {
                    auto hits = skk->Lookup(m.surface);
                    bool promoteSkkTop =
                        (m.pos == L"助動詞") &&
                        (m.surface.size() >= 2) &&
                        m.surface == m.lemmaReading &&
                        !(morphIndex > 0 &&
                          (morphemes[morphIndex - 1].pos == L"動詞" ||
                           morphemes[morphIndex - 1].pos == L"形容詞" ||
                           morphemes[morphIndex - 1].pos == L"助動詞")) &&
                        !IsShadowedAuxiliary(m.surface) &&
                        !hits.empty() &&
                        ReadsAs(hits[0], m.surface, analyzer);
                    if (promoteSkkTop)
                    {
                        b.candidates.insert(b.candidates.begin(), hits[0]);
                    }
                    for (auto& c : hits)
                    {
                        if (std::find(b.candidates.begin(), b.candidates.end(), c)
                            == b.candidates.end())
                        {
                            b.candidates.push_back(std::move(c));
                        }
                    }
                }
            }
            else if (isInflected)
            {
                // Verbs: build a kanji+kana form by mixing the lemma's kanji
                // stem ("食") with the surface's matched kana ending ("べ") to
                // get "食べ". When that succeeds (most regular conjugations)
                // it becomes the top candidate, beating the raw surface
                // "たべ". When the heuristic can't find a clean stitch
                // (promotional sounds — "いっ" / "すくっ" / "つっ" etc.) it
                // returns the surface unchanged, so we don't put garbage at
                // the front. The surface remains available as a fallback.
                std::wstring kanji = KanjifyByReading(m.surface, m.lemma, m.lemmaReading);
                // Reject the archaic short-verb kanji lemmas (IsArchaicShortVerbLemma).
                // We check the lemma, not the stitched result, because conjugated
                // forms yield partial kanji ("い" surface + "居る" lemma stitches
                // to just "居", which isn't the archaic full form but still comes
                // from the same archaic reading). Without this, innsuto-ru's
                // MeCab-inferred い(居る未然形)+ん led to 居ん at the top.
                //
                // 2026-07-03: same auxiliary deny-list as the isParticle branch —
                // 形容詞+く+「ない」 flows through this branch (UniDic-Lite tags
                // the trailing ない as 形容詞 with lemma 無い, KanjifyByReading
                // then synthesizes 無い and puts it at head, yielding e.g.
                // 「美しく無い」/「大きく無い」. Keep the auxiliary as kana at head;
                // 無い is still reachable at the tail via the skkCands loop.
                if (kanji != m.surface &&
                    !IsArchaicShortVerbLemma(m.lemma) &&
                    !IsShadowedAuxiliary(m.surface) && !trialMiru)
                {
                    b.candidates.push_back(kanji);
                }
                b.candidates.push_back(m.surface);
                if (skk && skk->IsLoaded())
                {
                    auto skkCands = skk->Lookup(m.surface);
                    for (auto& c : skkCands)
                    {
                        if (std::find(b.candidates.begin(), b.candidates.end(), c)
                            == b.candidates.end())
                        {
                            b.candidates.push_back(std::move(c));
                        }
                    }

                    // SKK keeps verb-stem alternates under okuri-ari entries
                    // keyed by stem reading: "ふr /振/触/降/...". The
                    // okuri-nashi lookup of "ふる" returns only "古". Recover
                    // 振る / 触る / 降る by aligning lemma+lemmaReading the
                    // same way KanjifyByReading does, then asking SKK for the
                    // okuri-ari stems and reattaching the surface inflection.
                    if (!m.lemma.empty() && !m.lemmaReading.empty())
                    {
                        std::wstring ls = m.lemma, rs = m.lemmaReading;
                        while (!ls.empty() && !rs.empty() &&
                            IsHiragana(ls.back()) && ls.back() == rs.back())
                        {
                            ls.pop_back();
                            rs.pop_back();
                        }
                        // rs is now the kanji-stem's reading (e.g. "ふ"). The
                        // surface must start with that reading for the
                        // reattachment to be sound — promotional 促音便 like
                        // "ふっ" wouldn't (no rs alignment), and we'd just skip.
                        if (!rs.empty() &&
                            m.surface.size() >= rs.size() &&
                            m.surface.compare(0, rs.size(), rs) == 0)
                        {
                            std::wstring tail = m.surface.substr(rs.size());
                            auto okuriStems = skk->LookupOkuri(rs);
                            for (const auto& stem : okuriStems)
                            {
                                std::wstring full = stem + tail;
                                if (std::find(b.candidates.begin(), b.candidates.end(), full)
                                    == b.candidates.end())
                                {
                                    b.candidates.push_back(std::move(full));
                                }
                            }
                        }
                    }
                }
                // A bare lemma would replace the typed ending (眠く -> 眠い).
                if (!m.lemma.empty() && m.lemma != m.surface &&
                    m.lemmaReading == m.surface &&
                    !LemmaRewritesKana(m.lemma, m.surface) &&
                    std::find(b.candidates.begin(), b.candidates.end(), m.lemma)
                    == b.candidates.end())
                {
                    b.candidates.push_back(m.lemma);
                }
                // Modern-usage top override for inflected forms, applied in a
                // deliberately conservative "move-only" mode: promote the
                // corpus-preferred kanji ONLY when it's already a candidate for
                // this exact surface (never front-insert). This fixes
                // つかって→浸かって (使っ is present via the SKK okuri-ari path
                // above, but the KanjifyByReading lemma 浸かる sat at the head)
                // while the ≥2-mora guard keeps single-mora 連用形 like「し」
                // from pulling in noun-usage overrides (し→市) that belong to
                // the noun branch. GetPreferred returns empty for readings not
                // in the table, so most verbs are untouched.
                // IsShadowedAuxiliary guard: kTable is noun-frequency-derived, so
                // auxiliary surfaces like ない/ます/です would be rewritten to their
                // noun homophones (ない→内 etc.) — block those explicitly.
                if (m.surface.size() >= 2 && !IsShadowedAuxiliary(m.surface) && !trialMiru &&
                    !IsQuotedSpeechVerb(morphemes, morphIndex))
                {
                    std::wstring pref = PreferredInflectedForm(m, analyzer, skk);
                    if (!pref.empty())
                    {
                        auto pit = std::find(b.candidates.begin(), b.candidates.end(), pref);
                        if (pit != b.candidates.end() && pit != b.candidates.begin())
                        {
                            b.candidates.erase(pit);
                            b.candidates.insert(b.candidates.begin(), pref);
                        }
                    }
                }
            }
            else
            {
                const std::wstring numericCounterKanji = PreferredNumericCounterKanji(morphemes, morphIndex);
                const bool contextualHou = IsContextualHou(morphemes, morphIndex);
                const bool preserveKana = IsKanaFunctionWord(m) || IsNumericCounter(morphemes, morphIndex) ||
                    IsKanaEvidentialSou(morphemes, morphIndex) ||
                    IsKanaFormalTame(morphemes, morphIndex) ||
                    (m.pos == L"感動詞" && morphIndex + 2 < morphemes.size() &&
                     morphemes[morphIndex + 1].surface == L"って" && morphemes[morphIndex + 2].lemma == L"言う");
                if (preserveKana)
                    b.candidates.push_back(m.surface);
                // Nouns and friends: UniDic lemma is the canonical kanji form
                // (e.g. surface "あした" -> lemma "明日"). That's the right
                // top choice. Append SKK alternates and the bare surface as
                // fallbacks.
                //
                // Exception: UniDic flags 感動詞 / フィラー like 「ん」 and
                // 「う」 with lemmas 「んー」 / 「うう」 — a phonetic-stretched
                // version of the surface that the user never typed and never
                // wants. Skip promoting the lemma in that case (see
                // LemmaIsStretchedFiller).
                bool lemmaIsStretchedSurface =
                    LemmaIsStretchedFiller(m.lemma, m.surface) ||
                    LemmaRewritesKana(m.lemma, m.surface);

                // SKK candidates for the surface. We may prefer SKK's top over
                // MeCab's lemma — UniDic-Lite occasionally returns pronoun-class
                // kanji (其れ / 彼 / 此処) as lemma for common hiragana surfaces
                // (ほん / かれ / ここ) where the user almost always wants the
                // noun homophone (本 / 彼女 / etc.) instead.
                //
                // GOTCHA: SkkDictionary::Load flattens okuri-ari stem entries
                // (e.g.「あかるi /明/」i-adjective synthesis, 「ですg /出過/」
                // verb 出過ぐ stem) into m_entries as SYNTHESIZED tops like
                // 「明い」and 「出過」. Those *look* like SKK candidates but
                // do NOT read back as the surface (「明い」reads as あかい,
                // not あかるい; 「出過」reads as しゅつか, not です). Promoting
                // them blindly regresses adjective + auxiliary readings.
                // Filter with `ReadsAs(top, surface, analyzer)` — only promote
                // when MeCab confirms the top actually reads as the surface.
                std::vector<std::wstring> skkCands;
                if (skk && skk->IsLoaded())
                    skkCands = skk->Lookup(m.surface);

                bool skkTopIsCleanForSurface =
                    !skkCands.empty() &&
                    ReadsAs(skkCands[0], m.surface, analyzer);

                // 1. SKK top (if it survives the ReadsAs filter).
                if (skkTopIsCleanForSurface &&
                    std::find(b.candidates.begin(), b.candidates.end(), skkCands[0]) == b.candidates.end())
                    b.candidates.push_back(skkCands[0]);

                // 2. MeCab lemma, unless it's the filler-stretched form or
                //    duplicates something already in the list.
                if (!lemmaIsStretchedSurface &&
                    !m.lemma.empty() && m.lemma != m.surface &&
                    std::find(b.candidates.begin(), b.candidates.end(), m.lemma)
                    == b.candidates.end())
                {
                    b.candidates.push_back(m.lemma);
                }

                // 3. Rest of SKK candidates. If skkTop wasn't promoted (didn't
                //    pass ReadsAs), start from index 0 so it lands after lemma
                //    rather than getting dropped entirely.
                size_t skkStart = skkTopIsCleanForSurface ? 1 : 0;
                for (size_t k = skkStart; k < skkCands.size(); ++k)
                {
                    if (std::find(b.candidates.begin(), b.candidates.end(),
                                  skkCands[k]) == b.candidates.end())
                    {
                        b.candidates.push_back(std::move(skkCands[k]));
                    }
                }

                // 4. Surface kana as a final fallback.
                if (std::find(b.candidates.begin(), b.candidates.end(), m.surface)
                    == b.candidates.end())
                {
                    b.candidates.push_back(m.surface);
                }
                if (b.candidates.empty()) b.candidates.push_back(m.surface);

                // 5. Contextual overrides & modern-usage top override.
                const bool skkTopIsKatakana = !skkCands.empty() &&
                    skkCands[0] == ToKatakana(m.surface) && skkCands[0] != m.surface;
                if (!numericCounterKanji.empty())
                {
                    auto cit = std::find(b.candidates.begin(), b.candidates.end(), numericCounterKanji);
                    if (cit != b.candidates.end())
                    {
                        b.candidates.erase(cit);
                        b.candidates.insert(b.candidates.begin(), numericCounterKanji);
                    }
                    else
                    {
                        b.candidates.insert(b.candidates.begin(), numericCounterKanji);
                    }
                }
                else if (contextualHou)
                {
                    auto hit = std::find(b.candidates.begin(), b.candidates.end(), L"方");
                    if (hit != b.candidates.end() && hit != b.candidates.begin())
                    {
                        b.candidates.erase(hit);
                        b.candidates.insert(b.candidates.begin(), L"方");
                    }
                }
                else if (!preserveKana && !skkTopIsKatakana)
                {
                    b.candidates = modernranking::PromoteToTop(m.surface, std::move(b.candidates));
                }
            }
            AppendRenyouCandidates(b.reading, analyzer, skk, b.candidates);
            if (morphIndex + 1 < morphemes.size() &&
                morphemes[morphIndex + 1].lemma == L"為さる")
            {
                std::vector<std::wstring> stems;
                AppendRenyouCandidates(m.surface, analyzer, skk, stems);
                if (!stems.empty())
                {
                    const auto found = std::find(b.candidates.begin(), b.candidates.end(), stems.front());
                    if (found != b.candidates.end()) std::rotate(b.candidates.begin(), found, found + 1);
                }
            }
            result.push_back(std::move(b));
        }
        return result;
    }

    bool ReadsAs(const std::wstring& candidate,
                 const std::wstring& expectedReading,
                 const MecabAnalyzer& analyzer)
    {
        if (candidate.empty() || expectedReading.empty()) return false;

        auto morphemes = analyzer.Analyze(candidate);
        if (morphemes.empty()) return false;

        std::wstring reading;
        reading.reserve(expectedReading.size());
        for (const auto& m : morphemes)
        {
            if (!m.pronunciation.empty()) reading += m.pronunciation;
            else reading += m.surface;
        }

        // Sentence-final は ↔ わ equivalence: greetings like
        // 「こんにちわ /今日は/」 spell the 助詞 as は in the candidate but
        // users type it as わ (romaji "wa"). Treat the two as equivalent
        // when they appear at the sentence end so this SKK entry survives
        // the direct-hit path's ReadsAs filter. Applies only to the LAST
        // character so 「はな→わな」 style shifts don't leak into normal
        // homophone lookups.
        auto normalizeTailHaWa = [](std::wstring s)
        {
            if (!s.empty() && s.back() == L'わ') s.back() = L'は';
            return s;
        };
        return normalizeTailHaWa(reading) == normalizeTailHaWa(expectedReading);
    }

    std::vector<std::wstring> SplitByReadings(
        const std::wstring& text,
        const std::vector<std::wstring>& expectedReadings,
        const MecabAnalyzer& analyzer)
    {
        if (text.empty() || expectedReadings.empty()) return {};

        auto morphemes = analyzer.Analyze(text);
        if (morphemes.empty()) return {};

        // Walk MeCab's morphemes and find boundaries where the cumulative
        // pronunciation length matches the cumulative expected-reading length.
        // Every expected boundary must land exactly on a morpheme boundary —
        // otherwise the split can't respect the caller's per-bunsetsu seams
        // and we bail. Note: uses pronunciation.size() not surface.size(); the
        // surface can be kanji while the reading is kana, so we compare on
        // the reading axis.
        std::vector<size_t> morphemeReadingCum;
        morphemeReadingCum.reserve(morphemes.size() + 1);
        morphemeReadingCum.push_back(0);
        for (const auto& m : morphemes)
        {
            size_t r = (!m.pronunciation.empty() ? m.pronunciation.size() : m.surface.size());
            morphemeReadingCum.push_back(morphemeReadingCum.back() + r);
        }

        // Total reading must match the concatenation of expectedReadings —
        // guards against Ollama drifting from the user's input.
        size_t expectedTotal = 0;
        for (const auto& r : expectedReadings) expectedTotal += r.size();
        if (morphemeReadingCum.back() != expectedTotal) return {};

        // Also each per-piece pronunciation must equal expectedReadings[i]
        // (not just the length): a same-length but different reading means
        // the surface belongs to a different reading of the boundary and the
        // per-clause commit would learn a bogus (reading, text) pair.
        std::vector<std::wstring> pieces;
        pieces.reserve(expectedReadings.size());
        size_t morphIdx = 0;
        size_t surfaceCur = 0;
        size_t readingCurExpected = 0;
        for (const auto& r : expectedReadings)
        {
            readingCurExpected += r.size();
            // Find the morpheme index whose cumulative reading matches
            // readingCurExpected. If no exact match, the boundary doesn't
            // align with MeCab's morphemes — bail.
            size_t nextMorphIdx = morphIdx;
            while (nextMorphIdx < morphemeReadingCum.size()
                && morphemeReadingCum[nextMorphIdx] < readingCurExpected)
                ++nextMorphIdx;
            if (nextMorphIdx >= morphemeReadingCum.size()
                || morphemeReadingCum[nextMorphIdx] != readingCurExpected)
                return {};

            // Assemble surface slice and its concatenated pronunciation for
            // the strict per-piece reading check.
            std::wstring pieceSurface;
            std::wstring piecePron;
            for (size_t k = morphIdx; k < nextMorphIdx; ++k)
            {
                pieceSurface += morphemes[k].surface;
                piecePron += (!morphemes[k].pronunciation.empty()
                                  ? morphemes[k].pronunciation
                                  : morphemes[k].surface);
            }
            if (piecePron != r) return {};

            pieces.push_back(std::move(pieceSurface));
            surfaceCur += 0; // unused; kept for future diagnostic
            morphIdx = nextMorphIdx;
        }
        if (pieces.size() != expectedReadings.size()) return {};
        return pieces;
    }

    bool LooksSuspect(const std::wstring& reading,
                      const MecabAnalyzer& analyzer)
    {
        // Trigger C (cheap, runs before any MeCab work): multiple 長音 marks
        // are a strong 外来語 signal — "えくすくらめーしょんまーく" has two
        // ー and UniDic-Lite has no entry for it, so the split shreds into
        // nonsense ("えー樟眩め～小んーまーく"). One ー is fine (common in
        // single katakana words MeCab knows), two suggests at least two
        // foreign words concatenated, which is exactly what the LLM
        // recombines well.
        {
            int choonpu = 0;
            for (wchar_t c : reading)
                if (c == L'ー') ++choonpu;
            if (choonpu >= 2) return true;
        }

        auto morphemes = analyzer.Analyze(reading);
        if (morphemes.empty()) return false;

        // Trigger A: lemma contains a kanji that's nearly always wrong in modern
        // writing. Fires regardless of morpheme count — "せいで" parses as exactly
        // 2 morphemes (所為 / で) and we still want to ask the LLM, so we can't
        // gate this on a 3+ split count.
        //
        // Multi-char compounds are checked char-by-char: a hit on "為" catches
        // both 所為 and 為に; a hit on 何 catches 如何. Expand as we hit new
        // "MeCab is being too literal" patterns in real usage.
        static constexpr std::wstring_view kSuspect =
            L"顎為居出御様等処時故沢殆凡矢兎宛何嘗只迄謂勿論尤所如唯";

        for (const auto& m : morphemes)
        {
            if (IsKanaAuxiliaryVerb(morphemes, static_cast<size_t>(&m - morphemes.data()))) continue;
            for (wchar_t c : m.lemma)
            {
                if (kSuspect.find(c) != std::wstring::npos) return true;
            }
        }

        // Trigger B: input was long but MeCab shredded it into many small pieces.
        // Compound nouns, katakana loanwords, and proper nouns tend to fragment
        // this way (UniDic-Lite has no "中学生" so it gives back 中 / 学生 or
        // even 中 / 学 / 生). The LLM almost always recombines these correctly.
        size_t independentPieces = morphemes.size();
        for (size_t i = 0; i < morphemes.size(); ++i)
            // A recognized trial auxiliary extends the preceding verb rather
            // than supplying evidence of an unknown word being shredded.
            if (IsKanaAuxiliaryVerb(morphemes, i)) --independentPieces;
        if (independentPieces >= 5 && reading.size() >= 6) return true;

        // Trigger E: 2-morpheme hiragana inputs where UniDic-Lite misanalyzes
        // a 五段 verb's 撥音便/促音便 stem as a noun / pronoun / 連体詞 /
        // 感動詞 instead of a 動詞. Real-world misses observed:
        //   しんだ → シン(名詞) + だ        (want: 死んだ)
        //   ふんだ → 其れ(代名詞) + だ      (want: 踏んだ)
        //   かんだ → 彼(代名詞) + だ        (want: 噛んだ)
        //   もんだ → 物(名詞) + だ          (want: 揉んだ)
        //   あんだ → 餡(名詞) + だ          (want: 編んだ)
        //   うんだ → うん(感動詞) + だ      (want: 産んだ)
        //   しんで → 芯(名詞) + だ          (want: 死んで)
        // Conditions kept narrow to avoid disturbing legitimate parses:
        //   - exactly 2 morphemes
        //   - morpheme[0].pos is not 動詞 / 形容詞 (= MeCab missed the verb)
        //   - morpheme[0].surface contains ん or っ (撥音便/促音便 marker)
        //   - morpheme[1].surface ∈ {だ, た, で, て} (past / connective aux)
        // Negative checks confirmed: ぱんだ / うんちく / せんだ → 1 morpheme
        // (skipped by size check); あんち → tail is ち (skipped by aux check);
        // のんだ / よんだ / すんだ / くんだ → morpheme[0].pos == 動詞
        // (skipped by pos check, so正常な MeCab 動詞解析は触らない).
        if (morphemes.size() == 2)
        {
            const auto& a = morphemes[0];
            const auto& b = morphemes[1];
            const bool tailIsAux =
                b.surface == L"だ" || b.surface == L"た" ||
                b.surface == L"で" || b.surface == L"て";
            const bool hasOnbinMarker =
                a.surface.find(L'ん') != std::wstring::npos ||
                a.surface.find(L'っ') != std::wstring::npos;
            const bool notVerbal = (a.pos != L"動詞" && a.pos != L"形容詞");
            if (tailIsAux && hasOnbinMarker && notVerbal) return true;
        }

        // Trigger F: a 感動詞 morpheme whose lemma is a phonetic-stretched
        // filler of its surface (ま→まー, ん→んー) inside a multi-morpheme
        // parse. Typed prose essentially never contains a mid-composition
        // filler — UniDic-Lite reaching for one means it failed to see the
        // verb spanning the boundary. Real-world miss (misconversion log
        // 2026-07-07):
        //   まよった → ま(感動詞,lemma まー) + よっ(因る) + た
        //   → joined as 間因った / まー因った  (want: 迷った)
        // Trigger E can't catch this — it requires exactly 2 morphemes.
        // Single-morpheme filler input (「ん」「まあ」 typed alone) stays
        // un-flagged via the size check.
        if (morphemes.size() >= 2)
        {
            for (const auto& m : morphemes)
            {
                if (m.pos == L"感動詞" &&
                    LemmaIsStretchedFiller(m.lemma, m.surface))
                    return true;
                // Standalone small kana tagged as 記号 (e.g. らっしゅ → らっし + ゅ)
                // indicates a shredded loanword parse.
                if (m.pos == L"記号" && m.surface.size() == 1)
                {
                    constexpr std::wstring_view kSmallKana = L"ぁぃぅぇぉゃゅょっゎァィゥェォャュョッヮ";
                    if (kSmallKana.find(m.surface[0]) != std::wstring_view::npos)
                        return true;
                }
            }
        }

        return false;
    }

    std::vector<std::wstring> MergeMecabVerbForms(
        const std::wstring& reading,
        const MecabAnalyzer& analyzer,
        const std::vector<std::wstring>& skkCandidates,
        const SkkDictionary* skkForDirectCheck)
    {
        const auto parsedReading = AnalyzeForConversion(reading, analyzer, skkForDirectCheck);
        if (parsedReading.size() >= 2 && IsNumericCounter(parsedReading, 1) &&
            std::all_of(parsedReading.begin() + 2, parsedReading.end(), [](const auto& m) { return m.pos == L"助詞"; }))
        {
            auto candidates = skkCandidates;
            const auto found = std::find(candidates.begin(), candidates.end(), reading);
            if (found != candidates.end()) candidates.erase(found);
            candidates.insert(candidates.begin(), reading);
            return candidates;
        }
        if (parsedReading.size() == 1 && parsedReading[0].surface == reading &&
            IsKanaFunctionWord(parsedReading[0]))
        {
            auto candidates = skkCandidates;
            const auto found = std::find(candidates.begin(), candidates.end(), reading);
            if (found != candidates.end()) candidates.erase(found);
            candidates.insert(candidates.begin(), reading);
            return candidates;
        }
        // SKK direct-entry short-circuit. When the reading has a hand-
        // written okuri-nashi entry, that entry is authoritative and MeCab's
        // stitch will happily fabricate compounds ("回際" for かいさい —
        // MeCab-Lite tags かい as 動詞 lemma=買う, then modernranking
        // rewrites surface かい → 回, さい lemma=際 stitches to 際, and the
        // "回際" fake lands at position 0 above the legitimate SKK direct
        // hits [開催, 快哉, 皆済]). Same class of failure would hit any
        // noun+noun compound whose halves each parse as a common verb 連用形
        // or single-kanji noun. When SKK owns the reading, trust SKK.
        if (skkForDirectCheck && skkForDirectCheck->HasDirectEntry(reading))
        {
            auto candidates = skkCandidates;
            AppendRenyouCandidates(reading, analyzer, skkForDirectCheck, candidates);
            return candidates;
        }

        const auto& morphemes = parsedReading;
        if (morphemes.empty()) return skkCandidates;

        // Confirm MeCab analyzed the whole reading. Partial coverage means
        // something's off (an unknown leading char, encoding mismatch, …) and
        // we don't want to splice a partial answer into the candidate list.
        std::wstring covered;
        for (const auto& m : morphemes) covered += m.surface;
        if (covered != reading) return skkCandidates;

        // When the parse itself is dubious (shredded 外来語, suspect archaic
        // lemma, filler misread — see LooksSuspect) the joined form is garbage
        // and must NOT be prepended over the caller's SKK hits. Misconversion
        // log 2026-07-06: 「さーびすざんぎょう」 has a hand-curated loanword
        // entry サービス残業, but the 5-morpheme shred さー/び/す/ざん/ぎょう
        // joined to 「さーびっ為ざんぎょう」 and landed at the head, and that's
        // what got committed. Trust the dictionary when MeCab is guessing.
        if (LooksSuspect(reading, analyzer)) return skkCandidates;

        // Only intervene when at least one morpheme is inflected. Pure-noun
        // multi-morpheme inputs ("おべんとう"→お/弁当) and single-noun inputs
        // ("あめ"→雨) are exactly where SKK's whole-word match shines — its
        // hand-curated alternates (雨/飴/天) beat MeCab's single guess. We
        // keep SKK first for those.
        bool hasInflected = false;
        for (const auto& m : morphemes)
        {
            if (m.pos == L"動詞" || m.pos == L"形容詞")
            {
                hasInflected = true;
                break;
            }
        }
        if (!hasInflected) return skkCandidates;

        // Compose the combined top form using the same per-morpheme rules
        // SplitMecab uses (verbs go through KanjifyByReading; nouns &
        // adjectives use lemma; particles / auxiliaries stay as their kana
        // surface). Keep this in lockstep with SplitMecab's verb / particle
        // branches so the two paths agree on what "MeCab's top answer" means.
        std::wstring mecabTop;
        for (const auto& m : morphemes)
        {
            const bool isParticle =
                m.pos == L"助詞" || m.pos == L"助動詞" || m.pos == L"記号";
            if (isParticle)
            {
                mecabTop += m.surface;
            }
            else if (m.pos == L"動詞" || m.pos == L"形容詞")
            {
                // 形容詞 must go through KanjifyByReading too, matching
                // SplitMecab's isInflected branch — the else-branch lemma
                // shortcut turned 「かろう」 (かろ=辛い 形容詞 + う) into a
                // prepended 「辛い」, a reading drift that shadowed the SKK
                // direct entry 過労 (found by the 2026-07-07 conjugation
                // sweep). KanjifyByReading bows out to the surface when the
                // lemma doesn't align, so mecabTop degrades to the raw kana
                // and the SKK hits keep the head.
                //
                // Same archaic short-verb guard as SplitMecab's verb branch:
                // する/いる/ある/なる must stay as the kana surface, not stitch
                // to 為/居/有/成.
                std::wstring k = IsArchaicShortVerbLemma(m.lemma)
                                     ? m.surface
                                     : KanjifyByReading(m.surface, m.lemma, m.lemmaReading);
                // Shadow-auxiliary guard: ない/ます/です/なかっ/なく/… tagged
                // as 形容詞・助動詞 by UniDic-Lite have KanjifyByReading
                // outputs (無い/鱒/出す/無かっ/無く/…) that shadow the
                // productive auxiliary. SplitMecab's isInflected branch
                // already refuses to push those over the surface (line
                // ~461); without the same gate here, "でない" builds
                // mecabTop 「で無い」and pins it above the SKK hits
                // [出ない, でない] the SKK direct entry contributes.
                const bool trialMiru = IsKanaAuxiliaryVerb(morphemes, static_cast<size_t>(&m - morphemes.data()));
                if (IsShadowedAuxiliary(m.surface) || trialMiru) k = m.surface;
                // Modern-usage override for homophonic 音便 stems. UniDic-Lite
                // picks a dictionary-correct but low-frequency lemma for some
                // て/た forms — つかっ → lemma 浸かる, so the stitch yields 浸かっ
                // and the whole reading「つかってよい」merges as「浸かって良い」.
                // Corpus frequency wants 使っ. When modernranking has a preferred
                // surface for this exact morpheme reading, use it in place of the
                // lemma stitch. The ≥2-mora guard keeps single-mora 連用形 (し/き/
                // …) from pulling in noun-usage overrides (し→市) that belong to
                // the noun path, matching SplitMecab's verb-branch guard.
                // IsShadowedAuxiliary guard: same reason as SplitMecab — block
                // ない/ます/です from being rewritten to their noun homophones.
                if (m.surface.size() >= 2 && !IsShadowedAuxiliary(m.surface) && !trialMiru &&
                    !IsQuotedSpeechVerb(morphemes, static_cast<size_t>(&m - morphemes.data())))
                {
                    std::wstring pref = PreferredInflectedForm(m, analyzer, skkForDirectCheck);
                    if (!pref.empty()) k = pref;
                }
                mecabTop += k;
            }
            else
            {
                const size_t idx = static_cast<size_t>(&m - morphemes.data());
                const std::wstring numericCounterKanji = PreferredNumericCounterKanji(morphemes, idx);
                const bool preserveKana = IsKanaFunctionWord(m) ||
                    IsKanaEvidentialSou(morphemes, idx) ||
                    IsKanaFormalTame(morphemes, idx);
                // Filler-stretch guard, same as SplitMecab's noun branch: a
                // 感動詞 lemma like まー for surface ま is never what the user
                // typed — keep the surface.
                if (!numericCounterKanji.empty())
                {
                    mecabTop += numericCounterKanji;
                }
                else
                {
                    mecabTop += (preserveKana || m.lemma.empty() || LemmaIsStretchedFiller(m.lemma, m.surface) ||
                                 LemmaRewritesKana(m.lemma, m.surface))
                                    ? m.surface
                                    : m.lemma;
                }
            }
        }

        // If MeCab produced nothing but the raw kana (KanjifyByReading bowed
        // out on every verb, lemma was empty everywhere) there's nothing to
        // prepend — let SKK win.
        if (mecabTop == reading) return skkCandidates;

        std::vector<std::wstring> merged;
        merged.reserve(1 + skkCandidates.size());
        merged.push_back(mecabTop);
        for (const auto& c : skkCandidates)
        {
            if (std::find(merged.begin(), merged.end(), c) == merged.end())
            {
                merged.push_back(c);
            }
        }
        return merged;
    }

    std::wstring ToKatakanaPublic(const std::wstring& s)
    {
        return ToKatakana(s);
    }

    Bunsetsu MakeBunsetsuFromReading(const std::wstring& reading,
                                     const MecabAnalyzer* analyzer,
                                     const SkkDictionary* skk)
    {
        Bunsetsu b;
        b.reading = reading;
        b.selected = 0;
        if (reading.empty())
        {
            b.candidates.push_back(reading);
            return b;
        }

        // 1. The reading itself first. Resize operations can land on short
        //    readings like "は" / "が" where SKK lookup returns kanji
        //    homophones (歯 / 葉 / 羽) — those should be available but never
        //    the default, because the user almost certainly wants the kana
        //    they typed. Pushing the reading at the head also guarantees
        //    JoinSelected never has an empty Selected() to concatenate.
        b.candidates.push_back(reading);

        // 2. Katakana version (when the reading is pure hiragana). Gives the
        //    user a one-keystroke katakana spelling without scrolling past
        //    the kanji homophones.
        auto kata = ToKatakana(reading);
        if (kata != reading)
            b.candidates.push_back(std::move(kata));

        // 3. MeCab joined form — handles inflected verbs / phrases SKK doesn't
        //    have as a single key ("みた" → 見た). Only adopt the combined form
        //    when it differs from the raw reading (otherwise we'd just push the
        //    kana again).
        if (analyzer)
        {
            auto morphemes = AnalyzeForConversion(reading, *analyzer, skk);
            std::wstring combined;
            for (const auto& m : morphemes)
            {
                const bool isParticle =
                    m.pos == L"助詞" || m.pos == L"助動詞" || m.pos == L"記号";
                if (isParticle)
                    combined += m.surface;
                else if (m.pos == L"動詞" || m.pos == L"形容詞")
                    combined += (IsArchaicShortVerbLemma(m.lemma) || IsShadowedAuxiliary(m.surface) ||
                                 IsKanaAuxiliaryVerb(morphemes, static_cast<size_t>(&m - morphemes.data())))
                                    ? m.surface
                                    : KanjifyByReading(m.surface, m.lemma, m.lemmaReading);
                else
                    combined += (IsKanaFunctionWord(m) || m.lemma.empty() || LemmaIsStretchedFiller(m.lemma, m.surface) ||
                                 LemmaRewritesKana(m.lemma, m.surface))
                                    ? m.surface
                                    : m.lemma;
            }
            if (!combined.empty() && combined != reading &&
                std::find(b.candidates.begin(), b.candidates.end(), combined)
                == b.candidates.end())
            {
                b.candidates.push_back(std::move(combined));
            }
        }

        // 4. SKK whole-reading lookup last — homophones (雨/飴/天 for "あめ",
        //    歯/葉/羽 for "は") are useful alternates but ranked below the
        //    typed kana and the MeCab joined form.
        if (skk && skk->IsLoaded())
        {
            auto hits = skk->Lookup(reading);
            if (analyzer)
                hits = MergeMecabVerbForms(reading, *analyzer, hits, skk);
            for (auto& c : hits)
            {
                if (std::find(b.candidates.begin(), b.candidates.end(), c)
                    == b.candidates.end())
                {
                    b.candidates.push_back(std::move(c));
                }
            }
        }

        if (analyzer) AppendRenyouCandidates(reading, *analyzer, skk, b.candidates);
        return b;
    }

    // Merge adjacent bunsetsu whose concatenated reading has a LearningStore
    // fav. Longest-match wins at each anchor position; the merged bunsetsu's
    // candidate list is (fav, ...bounded combinations of all merged pieces,
    // deduplicated). Preserves the ghost-fav override behavior: even if the
    // fav wasn't in any child bunsetsu's candidates, we prepend it — the
    // user's committed choice on the whole reading is authoritative.
    std::vector<Bunsetsu> MergeByLearning(std::vector<Bunsetsu> parts,
                                          const LearningStore* learning,
                                          const AppContext& ctx)
    {
        if (!learning || parts.size() < 2) return parts;

        std::vector<Bunsetsu> out;
        out.reserve(parts.size());
        size_t i = 0;
        while (i < parts.size())
        {
            // Try the longest possible span first — a learned entry for a
            // longer reading (「さんどろーねはた」) must beat a learned
            // entry for a strict prefix (「さんどろーね」) when both exist,
            // even though the prefix would also succeed on its own. Walking
            // j from the end down finds the longest hit at this anchor.
            size_t bestEnd = i; // exclusive end; bestEnd == i means "no merge"
            std::wstring bestFav;
            std::wstring bestReading;
            for (size_t j = parts.size(); j > i + 1; --j)
            {
                std::wstring combined;
                for (size_t k = i; k < j; ++k) combined += parts[k].reading;
                if (combined.empty()) continue;
                std::wstring fav = learning->GetFav(combined, ctx);
                if (!fav.empty())
                {
                    bestEnd = j;
                    bestFav = std::move(fav);
                    bestReading = std::move(combined);
                    break;
                }
            }

            if (bestEnd > i)
            {
                Bunsetsu merged;
                merged.reading = std::move(bestReading);
                merged.candidates.push_back(bestFav);
                // Every alternative must cover the entire merged reading.
                // A union of child candidates let 「で」replace「かいぎで」.
                // Bound the Cartesian product, but append EVERY child before
                // publishing any alternative (including when a child is empty).
                constexpr size_t kMaxAlternatives = 32;
                std::vector<std::wstring> combinations = {L""};
                for (size_t k = i; k < bestEnd; ++k)
                {
                    std::vector<std::wstring> options;
                    for (const auto& c : parts[k].candidates)
                    {
                        if (!c.empty() && std::find(options.begin(), options.end(), c) == options.end())
                            options.push_back(c);
                        if (options.size() == kMaxAlternatives) break;
                    }
                    if (options.empty()) options.push_back(parts[k].reading);
                    std::vector<std::wstring> next;
                    for (const auto& prefix : combinations)
                    {
                        for (const auto& suffix : options)
                        {
                            std::wstring candidate = prefix + suffix;
                            if (std::find(next.begin(), next.end(), candidate) == next.end())
                                next.push_back(std::move(candidate));
                            if (next.size() == kMaxAlternatives) break;
                        }
                        if (next.size() == kMaxAlternatives) break;
                    }
                    combinations = std::move(next);
                }
                for (auto& candidate : combinations)
                {
                    if (!candidate.empty() && candidate != bestFav)
                        merged.candidates.push_back(std::move(candidate));
                }
                merged.selected = 0;
                out.push_back(std::move(merged));
                i = bestEnd;
            }
            else
            {
                out.push_back(std::move(parts[i]));
                ++i;
            }
        }
        return out;
    }

    namespace
    {
        bool IsOpenBracketSurface(const std::wstring& s)
        {
            if (s.size() != 1) return false;
            switch (s[0])
            {
            case L'「': case L'『': case L'（': case L'(': case L'[':
            case L'【': case L'〈': case L'《':
                return true;
            default:
                return false;
            }
        }

        bool IsTrailingPunctOrCloseSurface(const std::wstring& s)
        {
            if (s.empty()) return false;
            for (wchar_t c : s)
            {
                switch (c)
                {
                case L'、': case L'。': case L'，': case L'．':
                case L'！': case L'？': case L'!': case L'?':
                case L'」': case L'』': case L'）': case L')': case L']':
                case L'】': case L'〉': case L'》': case L'・': case L'…':
                    break;
                default:
                    return false;
                }
            }
            return true;
        }

        bool IsStandaloneTemporalOrAdverbialNoun(const std::wstring& reading)
        {
            static constexpr const wchar_t* kWords[] = {
                L"きょう", L"きのう", L"あした", L"あす", L"あさって", L"おととい",
                L"いま", L"さっき", L"こんかい", L"じかい", L"ぜんかい",
                L"こんしゅう", L"らいしゅう", L"せんしゅう",
                L"こんげつ", L"らいげつ", L"せんげつ",
                L"ことし", L"らいねん", L"きょねん",
                L"まいにち", L"まいしゅう", L"まいつき", L"まいとし",
                L"ときどき", L"いつも", L"ぜんぶ", L"すべて", L"みんな",
                L"ここ", L"そこ", L"あそこ", L"どこ",
            };
            for (const wchar_t* w : kWords)
            {
                if (reading == w) return true;
            }
            return false;
        }

        bool IsSuruVerb(const MecabMorpheme& m)
        {
            return m.pos == L"動詞" &&
                (m.lemma == L"為る" || m.lemma == L"する" ||
                 m.cType.find(L"サ行変格") != std::wstring::npos);
        }

        bool IsContentPosForPrefix(const std::wstring& pos)
        {
            return pos == L"名詞" || pos == L"代名詞" || pos == L"動詞" ||
                pos == L"形容詞" || pos == L"形状詞" || pos == L"接頭辞";
        }

        bool IsFunctionPos(const std::wstring& pos)
        {
            return pos == L"助詞" || pos == L"助動詞";
        }

        struct PartMorphInfo
        {
            MecabMorpheme first;
            MecabMorpheme last;
            bool valid = false;
        };

        std::vector<PartMorphInfo> MapPartsToMorphemes(
            const std::vector<Bunsetsu>& parts,
            const MecabAnalyzer& analyzer)
        {
            // Analyze the converted surface text (kanji/katakana + kana) rather than
            // raw hiragana: UniDic-Lite resolves POS far more accurately on converted
            // surfaces (e.g. 「テスト」 is 名詞, whereas raw 「てすと」 splits as て[助詞]+す+と).
            std::wstring fullSurface;
            for (const auto& p : parts) fullSurface += p.Selected();

            const auto morphs = analyzer.Analyze(fullSurface);
            std::vector<std::pair<size_t, size_t>> morphSpans;
            morphSpans.reserve(morphs.size());
            size_t mOff = 0;
            for (const auto& m : morphs)
            {
                morphSpans.push_back({mOff, mOff + m.surface.size()});
                mOff += m.surface.size();
            }

            std::vector<PartMorphInfo> infos(parts.size());
            size_t pOff = 0;
            for (size_t i = 0; i < parts.size(); ++i)
            {
                const std::wstring& sel = parts[i].Selected();
                const size_t pStart = pOff;
                const size_t pEnd = pOff + sel.size();
                pOff = pEnd;

                size_t firstIdx = static_cast<size_t>(-1);
                size_t lastIdx = static_cast<size_t>(-1);
                for (size_t mi = 0; mi < morphs.size(); ++mi)
                {
                    const size_t ms = morphSpans[mi].first;
                    const size_t me = morphSpans[mi].second;
                    if (me <= pStart) continue;
                    if (ms >= pEnd) break;
                    if (firstIdx == static_cast<size_t>(-1)) firstIdx = mi;
                    lastIdx = mi;
                }

                if (firstIdx != static_cast<size_t>(-1))
                {
                    infos[i].first = morphs[firstIdx];
                    infos[i].last = morphs[lastIdx];
                    infos[i].valid = true;
                }
                else if (!sel.empty())
                {
                    auto local = analyzer.Analyze(sel);
                    if (!local.empty())
                    {
                        infos[i].first = local.front();
                        infos[i].last = local.back();
                        infos[i].valid = true;
                    }
                }
            }
            return infos;
        }

        Bunsetsu MergeClauseGroup(
            const std::vector<Bunsetsu>& parts,
            const std::vector<PartMorphInfo>& infos,
            size_t start,
            size_t end,
            const SkkDictionary* skk)
        {
            if (end - start == 1)
                return parts[start];

            Bunsetsu merged;
            std::wstring topJoined;
            for (size_t i = start; i < end; ++i)
            {
                merged.reading += parts[i].reading;
                topJoined += parts[i].Selected();
            }

            constexpr size_t kMaxClauseCandidates = 28;
            auto appendUnique = [&](const std::wstring& cand) {
                if (cand.empty() || merged.candidates.size() >= kMaxClauseCandidates) return;
                if (std::find(merged.candidates.begin(), merged.candidates.end(), cand)
                    == merged.candidates.end())
                {
                    merged.candidates.push_back(cand);
                }
            };

            // Candidate 0: always preserve the exact joined top conversion.
            appendUnique(topJoined);

            // Identify the leading content span (before the first function/trailing-punct part).
            size_t contentEnd = start;
            while (contentEnd < end)
            {
                const bool isFunc = infos[contentEnd].valid &&
                    (IsFunctionPos(infos[contentEnd].first.pos) ||
                     IsTrailingPunctOrCloseSurface(parts[contentEnd].reading));
                if (isFunc && contentEnd > start)
                    break;
                ++contentEnd;
            }

            // If the content head spans multiple morphemes (e.g. 日本 + 語 + の),
            // also query SKK for the joined content reading and attach the suffix tail.
            if (skk && skk->IsLoaded() && contentEnd - start >= 2)
            {
                std::wstring contentReading;
                for (size_t i = start; i < contentEnd; ++i)
                    contentReading += parts[i].reading;
                std::wstring tailTop;
                for (size_t i = contentEnd; i < end; ++i)
                    tailTop += parts[i].Selected();

                auto skkHits = skk->Lookup(contentReading);
                for (size_t k = 0; k < skkHits.size() && k < 10; ++k)
                    appendUnique(skkHits[k] + tailTop);
            }

            // Expand alternatives for each content part (holding other parts at their top).
            for (size_t pivot = start; pivot < contentEnd; ++pivot)
            {
                if (parts[pivot].candidates.size() <= 1) continue;

                std::wstring prefixTop;
                for (size_t i = start; i < pivot; ++i) prefixTop += parts[i].Selected();
                std::wstring suffixTop;
                for (size_t i = pivot + 1; i < end; ++i) suffixTop += parts[i].Selected();

                size_t addedForPivot = 0;
                for (const auto& alt : parts[pivot].candidates)
                {
                    if (addedForPivot >= 12) break;
                    appendUnique(prefixTop + alt + suffixTop);
                    ++addedForPivot;
                }
            }

            // Always keep the literal hiragana reading as a reachable fallback.
            appendUnique(merged.reading);
            merged.selected = 0;
            return merged;
        }
    } // anonymous namespace

    std::vector<Bunsetsu> GroupIntoBunsetsu(std::vector<Bunsetsu> morphemeParts,
                                            const MecabAnalyzer& analyzer,
                                            const SkkDictionary* skk)
    {
        if (morphemeParts.size() <= 1 || !analyzer.IsReady())
            return morphemeParts;

        const auto infos = MapPartsToMorphemes(morphemeParts, analyzer);

        struct ClauseRange
        {
            size_t start = 0;
            size_t end = 0;
            bool hasFunctionWord = false;
            bool startsWithPrefix = false;
            bool endsWithPrefix = false;
            bool endsWithOpenBracket = false;
            bool lastIsNoun = false;
            bool lastIsSuruStem = false;
            bool lastIsStandaloneTemporal = false;
            size_t contentReadingLen = 0;
        };

        auto initClause = [&](size_t idx) -> ClauseRange {
            ClauseRange c{};
            c.start = idx;
            c.end = idx + 1;
            const auto& info = infos[idx];
            const std::wstring& r = morphemeParts[idx].reading;
            c.endsWithOpenBracket = IsOpenBracketSurface(r);
            if (info.valid)
            {
                c.hasFunctionWord = IsFunctionPos(info.last.pos) || IsTrailingPunctOrCloseSurface(r);
                c.startsWithPrefix = (info.first.pos == L"接頭辞");
                c.endsWithPrefix = (info.last.pos == L"接頭辞");
                c.lastIsNoun = (info.last.pos == L"名詞");
                c.lastIsSuruStem = (info.last.pos == L"名詞" || info.last.pos == L"形状詞" ||
                                    (c.startsWithPrefix && info.last.pos == L"動詞"));
                c.lastIsStandaloneTemporal = c.lastIsNoun && IsStandaloneTemporalOrAdverbialNoun(r);
            }
            if (!c.hasFunctionWord)
                c.contentReadingLen = r.size();
            return c;
        };

        std::vector<ClauseRange> clauses;
        clauses.push_back(initClause(0));

        for (size_t i = 1; i < morphemeParts.size(); ++i)
        {
            ClauseRange& cur = clauses.back();
            const auto& info = infos[i];
            const std::wstring& r = morphemeParts[i].reading;

            bool attach = false;
            if (cur.endsWithOpenBracket)
            {
                attach = true;
            }
            else if (IsTrailingPunctOrCloseSurface(r))
            {
                attach = true;
            }
            else if (info.valid)
            {
                const std::wstring& nextFirstPos = info.first.pos;
                if (IsFunctionPos(nextFirstPos))
                {
                    // Particles and auxiliaries attach to the preceding clause.
                    attach = true;
                }
                else if (nextFirstPos == L"接尾辞" && !cur.hasFunctionWord)
                {
                    // Suffixes (さん / 的 / 人 / 円 / etc.) attach to the content stem.
                    attach = true;
                }
                else if (cur.endsWithPrefix && !cur.hasFunctionWord && IsContentPosForPrefix(nextFirstPos))
                {
                    // Prefix (お / ご / 第 / 不 / etc.) attaches to the following content word.
                    attach = true;
                }
                else if (cur.lastIsSuruStem && !cur.hasFunctionWord && IsSuruVerb(info.first))
                {
                    // Suru-verb compound (変換する / 確認します / お願いします).
                    attach = true;
                }
                else if (cur.lastIsNoun && !cur.hasFunctionWord &&
                         !cur.lastIsStandaloneTemporal &&
                         nextFirstPos == L"名詞" &&
                         !IsStandaloneTemporalOrAdverbialNoun(r) &&
                         cur.contentReadingLen + r.size() <= 10)
                {
                    // Compound nouns (日本語 / 変換精度 / 東京都), bounded to avoid
                    // gluing unrelated consecutive noun phrases together.
                    attach = true;
                }
            }

            if (attach)
            {
                cur.end = i + 1;
                cur.endsWithOpenBracket = IsOpenBracketSurface(r);
                if (info.valid)
                {
                    if (IsFunctionPos(info.last.pos) || IsTrailingPunctOrCloseSurface(r))
                        cur.hasFunctionWord = true;
                    cur.endsWithPrefix = (info.last.pos == L"接頭辞");
                    cur.lastIsNoun = (info.last.pos == L"名詞");
                    cur.lastIsSuruStem = (info.last.pos == L"名詞" || info.last.pos == L"形状詞" ||
                                          (cur.startsWithPrefix && info.last.pos == L"動詞"));
                    cur.lastIsStandaloneTemporal = cur.lastIsNoun && IsStandaloneTemporalOrAdverbialNoun(r);
                }
                if (!cur.hasFunctionWord)
                    cur.contentReadingLen += r.size();
            }
            else
            {
                clauses.push_back(initClause(i));
            }
        }

        std::vector<Bunsetsu> grouped;
        grouped.reserve(clauses.size());
        for (const auto& c : clauses)
        {
            grouped.push_back(MergeClauseGroup(morphemeParts, infos, c.start, c.end, skk));
        }
        return grouped;
    }
} // namespace bunsetsu
