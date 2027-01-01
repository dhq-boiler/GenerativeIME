#include "bunsetsu.h"
#include "modernranking.h"
#include "skkdictionary.h"
#include "mecabanalyzer.h"
#include "learningstore.h"

#include <algorithm>
#include <climits>
#include <span>
#include <unordered_set>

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
                     m.lemma == L"頂く" || m.lemma == L"行く" || m.lemma == L"呉れる")) ||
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

        bool IsKanaFormalNoun(const std::vector<MecabMorpheme>& parts, size_t i)
        {
            if (i == 0) return false;
            if (parts[i].pos == L"接尾辞" && parts[i].surface == L"ごと" && parts[i].lemma == L"毎")
                return true;
            if (parts[i].pos != L"名詞") return false;
            if (parts[i].surface == L"とき" && parts[i].lemma == L"時")
            {
                const auto& prev = parts[i - 1];
                // A continuative form can be a noun, as in 差し戻し時.
                return (prev.pos == L"動詞" && prev.surface == prev.lemmaReading) ||
                    prev.pos == L"形容詞" || prev.pos == L"助動詞" ||
                    prev.surface == L"の" || prev.surface == L"ある";
            }
            if (parts[i].surface == L"こと" && parts[i].lemma == L"事")
                return parts[i - 1].pos == L"動詞" || parts[i - 1].pos == L"助動詞" ||
                    parts[i - 1].pos == L"形容詞";
            if (parts[i].surface == L"なし" && parts[i].lemma == L"無し")
                return parts[i - 1].pos == L"名詞" || parts[i - 1].pos == L"接尾辞";
            if (parts[i].surface == L"まま")
                return parts[i - 1].pos == L"助詞" && parts[i - 1].surface == L"の";
            if (parts[i].surface != L"ため" || parts[i].lemma != L"為") return false;
            const auto& prev = parts[i - 1].pos;
            return prev == L"動詞" || prev == L"形容詞" || prev == L"助動詞" || prev == L"連体詞";
        }

        bool IsKanaDependentVerb(const std::vector<MecabMorpheme>& parts, size_t i)
        {
            if (!i || parts[i].pos != L"動詞") return false;
            const auto& prev = parts[i - 1];
            if (parts[i].lemma == L"因る")
                return prev.pos == L"助詞" && prev.surface == L"に";
            return parts[i].lemma == L"出来る" && prev.pos == L"名詞" &&
                (prev.canTakeSuru || prev.surface.size() >= 3);
        }

        bool IsKanaModalYou(const std::vector<MecabMorpheme>& parts, size_t i)
        {
            if (i == 0 || i + 1 >= parts.size() || parts[i].pos != L"形状詞" ||
                parts[i].surface != L"よう" || parts[i].lemma != L"様") return false;
            const auto& next = parts[i + 1];
            return next.pos == L"助動詞" && next.lemma == L"だ" &&
                (next.surface == L"に" || next.surface == L"な");
        }

        bool IsContextualHou(const std::vector<MecabMorpheme>& parts, size_t i)
        {
            if (i == 0 || parts[i].surface != L"ほう" || parts[i].lemma != L"方") return false;
            const auto& prev = parts[i - 1];
            return (prev.pos == L"助詞" && prev.surface == L"の") ||
                prev.pos == L"助動詞" || prev.pos == L"動詞" ||
                prev.pos == L"形容詞" || prev.pos == L"連体詞";
        }

        bool IsSuruEnding(std::wstring_view tail)
        {
            return tail == L"し" || tail.starts_with(L"する") || tail.starts_with(L"した") ||
                tail.starts_with(L"して") || tail.starts_with(L"します") || tail.starts_with(L"しまし") ||
                tail.starts_with(L"しない") || tail.starts_with(L"され");
        }

        bool TryNormalizeNoun(std::vector<MecabMorpheme>& parsed, const std::wstring& candidate,
            const std::wstring& reading, bool allowCompound)
        {
            if (parsed.empty() || parsed.front().pos != L"名詞") return false;
            if (allowCompound && parsed.size() == 2 && parsed[1].pos == L"接尾辞" &&
                parsed[1].surface == L"者")
            {
                parsed[0].lemmaReading += parsed[1].lemmaReading;
                parsed[0].lemma = candidate;
                parsed[0].canTakeSuru = false;
                parsed.pop_back();
            }
            return parsed.size() == 1 && (parsed[0].canTakeSuru || allowCompound) &&
                parsed[0].lemmaReading == reading;
        }

        void RestoreFragmentedNouns(std::vector<MecabMorpheme>& parts, const std::wstring& reading,
            const MecabAnalyzer& analyzer, const SkkDictionary& dictionary)
        {
            // A dictionary hit alone can swallow particles (気が → 飢餓)
            // or turn a progressive ending into 指定. Require evidence both
            // from the kana boundaries and from UniDic's noun classification.
            size_t offset = 0;
            for (size_t i = 0; i < parts.size(); ++i)
            {
                if (i) offset += parts[i - 1].surface.size();
                if (i && parts[i - 1].pos != L"助詞" && parts[i - 1].pos != L"名詞" &&
                    parts[i - 1].pos != L"接頭辞") continue;
                // Keep 分 attached in 区分 + 欠落, but don't reject every
                // suffix: UniDic also tags ちょう in 期限超過 as one.
                if (i && parts[i].pos == L"接尾辞" &&
                    dictionary.HasDirectEntry(parts[i - 1].surface + parts[i].surface)) continue;
                std::wstring covered;
                bool symbol = false;
                bool auxiliary = false;
                for (size_t j = i; j < parts.size() && j < i + 4; ++j)
                {
                    const auto& part = parts[j];
                    // は and が are real boundaries in 作成は and 案が.
                    // In contrast, UniDic splits 承認 into しょう / に / ん.
                    if (part.pos == L"助詞" &&
                        (part.surface == L"は" || part.surface == L"が" || part.surface == L"を" ||
                         part.surface == L"の" || part.surface == L"で" || part.surface == L"と" ||
                         (part.surface == L"に" && (j + 1 == parts.size() || parts[j + 1].surface != L"ん"))))
                        break;
                    // UniDic may attach する to the last kanji of the stem
                    // (照合する → しょう + 号する). Only split a verified サ変 verb.
                    size_t ending = 0;
                    if (j > i && part.cType == L"サ行変格" && part.lemma != L"為る")
                    {
                        if (part.surface.ends_with(L"する")) ending = 2;
                        else if (part.surface.ends_with(L"し")) ending = 1;
                    }
                    covered += part.surface;
                    if (covered.size() - ending > 8 || !std::all_of(part.surface.begin(), part.surface.end(), IsHiragana)) break;
                    const auto joined = covered.substr(0, covered.size() - ending);
                    symbol |= part.pos == L"記号";
                    auxiliary |= part.pos == L"助動詞" &&
                        (part.surface == L"り" || part.surface == L"ん" || j == i);
                    if (reading.compare(offset, covered.size(), covered) != 0) return;
                    const auto tail = std::wstring_view(reading).substr(offset + joined.size());
                    const bool suru = IsSuruEnding(tail);
                    if (joined.size() < 3 || (i == 0 && tail.empty())) continue;
                    const bool nounAfterNo = joined == L"してい" && tail.empty() && i && parts[i - 1].surface == L"の";
                    if (joined.starts_with(L"して") && !nounAfterNo && !(joined == L"してい" && suru)) continue;
                    const bool beforeSymbols = j > i && part.surface == L"し" &&
                        j + 1 < parts.size() && parts[j + 1].pos == L"記号";
                    const bool fragmented = j > i && (symbol || auxiliary);
                    // UniDic can split the initial mora of 認証 or 変更
                    // into a particle and a standalone ん.
                    const bool nasal = j >= i + 2 && parts[i].surface.size() == 1 &&
                        parts[i + 1].surface == L"ん" && part.surface.size() >= 2;
                    const bool nounBoundary = !ending && (j + 1 == parts.size() || parts[j + 1].pos == L"助詞");
                    // よ can be tagged as a sentence-ending particle even
                    // between a noun and やく in 実行予約.
                    const bool nounPair = j == i + 1 && nounBoundary &&
                        (parts[i].pos == L"名詞" || parts[i].surface == L"よ") &&
                        (part.pos == L"名詞" || part.pos == L"副詞") &&
                        parts[i].surface.size() <= 2 && part.surface.size() <= 2;
                    if (!nasal && !nounPair && !fragmented && !suru && !nounAfterNo && !beforeSymbols &&
                        (j == i || (part.pos != L"助詞" && part.pos != L"感動詞"))) continue;
                    if (!dictionary.HasDirectEntry(joined) || dictionary.IsUserDictReading(joined)) continue;
                    if (tail.starts_with(L"しゃ") && j + 1 < parts.size() &&
                        parts[j + 1].surface == L"しゃ" && dictionary.HasDirectEntry(joined + L"しゃ"))
                        continue;
                    const auto hits = dictionary.Lookup(joined);
                    bool restored = false;
                    for (size_t k = 0; k < hits.size() && k < (suru ? 3u : 1u); ++k)
                    {
                        const bool compound = fragmented && !suru && k == 0 &&
                            (parts[i].pos == L"助動詞" || parts[i].pos == L"記号" || part.surface == L"しゃ" ||
                             (symbol && nounBoundary && parts[i].pos == L"連体詞")) &&
                            hits[k].size() >= 2 &&
                            std::all_of(hits[k].begin(), hits[k].end(), [](wchar_t c) {
                                return c >= L'一' && c <= L'龯';
                            });
                        auto parsed = analyzer.Analyze(hits[k]);
                        const bool adverb = hits[k] == L"再度" && part.surface == L"ど" &&
                            j + 1 < parts.size() && (parts[j + 1].pos == L"動詞" || parts[j + 1].pos == L"名詞");
                        if (!TryNormalizeNoun(parsed, hits[k], joined, compound || adverb)) continue;
                        parsed[0].surface = parsed[0].pronunciation = joined;
                        parsed[0].restoredSahen = parsed[0].canTakeSuru;
                        parts[i] = std::move(parsed[0]);
                        if (ending)
                        {
                            auto& verb = parts[j];
                            verb.surface = verb.pronunciation = verb.surface.substr(verb.surface.size() - ending);
                            verb.lemma = L"為る";
                            verb.lemmaReading = L"する";
                        }
                        parts.erase(parts.begin() + i + 1, parts.begin() + j + (ending ? 0 : 1));
                        restored = true;
                        break;
                    }
                    if (restored) break;
                }
            }
        }

        std::vector<MecabMorpheme> AnalyzeForConversion(const std::wstring& reading,
            const MecabAnalyzer& analyzer, const SkkDictionary* dictionary)
        {
            auto parts = analyzer.Analyze(reading);
            if (!dictionary || !dictionary->IsLoaded()) return parts;
            RestoreFragmentedNouns(parts, reading, analyzer, *dictionary);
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
            if (m.pos == L"接続詞" && m.surface == L"で") return true;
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

        // A blanket exception for 記号 or 助動詞 would also swallow
        // punctuation and genuine verb endings.
        bool IsFragmentedNounWithSuffix(const std::vector<MecabMorpheme>& parts, size_t i,
            const SkkDictionary& skk, const MecabAnalyzer& analyzer)
        {
            if (i + 2 >= parts.size()) return false;
            const bool inProgress = parts[i].pos == L"記号" && parts[i + 1].pos == L"接頭辞" &&
                parts[i + 2].pos == L"名詞" && parts[i + 2].surface.ends_with(L"ちゅう");
            const bool purpose = parts[i].pos == L"動詞" && parts[i + 1].surface == L"ん" &&
                parts[i + 1].pos == L"助動詞" && parts[i + 2].surface == L"よう";
            if (!inProgress && !purpose) return false;
            const auto reading = parts[i].surface + parts[i + 1].surface + parts[i + 2].surface;
            if (!skk.HasDirectEntry(reading)) return false;
            const auto hits = skk.Lookup(reading);
            if (hits.empty()) return false;
            const auto parsed = analyzer.Analyze(hits.front());
            return parsed.size() == 2 && parsed[0].pos == L"名詞" &&
                parsed[1].pos == L"接尾辞" && parsed[1].surface == (inProgress ? L"中" : L"用") &&
                parsed[0].lemmaReading + parsed[1].lemmaReading == reading;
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
                if (lexicalEnd == i && IsFragmentedNounWithSuffix(in, i, *skk, analyzer))
                    lexicalEnd = i + 3;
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
                    // 指定子 is a noun, but 指定 + し + た is a past tense.
                    if (in[i].restoredSahen && in[i + 1].lemma == L"為る") return false;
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
                    // A broader 副詞 + か rule would also rewrite どうか.
                    if (span == 2 && i + 2 < in.size() && in[i + 1].pos == L"助詞" &&
                        (in[i + 2].pos == L"名詞" || in[i + 2].pos == L"助詞") &&
                        ((in[i].surface == L"つい" && in[i + 1].surface == L"か") ||
                         (in[i].surface == L"し" && in[i + 1].surface == L"けん")))
                    {
                        const auto reading = in[i].surface + in[i + 1].surface;
                        const auto hits = skk->Lookup(reading);
                        if (skk->HasDirectEntry(reading) && !hits.empty())
                        {
                            const auto parsed = analyzer.Analyze(hits.front());
                            recoverNoun = parsed.size() == 1 && parsed[0].pos == L"名詞" &&
                                parsed[0].lemmaReading == reading;
                        }
                    }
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

    static bool ReadNounTerm(const std::wstring& kana, const SkkDictionary& skk,
        const MecabAnalyzer& analyzer, MecabMorpheme& term)
    {
        if (skk.IsUserDictReading(kana)) return false;
        const auto words = skk.Lookup(kana);
        if (words.empty()) return false;
        const auto& word = words.front();
        const bool katakana = word == ToKatakana(kana);
        if (!katakana && (word.size() < 2 || word.size() > 4 ||
            !std::all_of(word.begin(), word.end(), [](wchar_t c) { return c >= L'一' && c <= L'龯'; })))
            return false;
        const auto parsed = analyzer.Analyze(word);
        if (parsed.empty() || parsed.size() > 2 ||
            (parsed.front().pos != L"名詞" && parsed.front().pos != L"形状詞")) return false;
        if (parsed.size() == 2 && parsed.back().pos != L"接尾辞") return false;
        auto reading = parsed.front().lemmaReading;
        if (parsed.size() == 2) reading += parsed.back().lemmaReading;
        if (reading != kana) return false;
        term.surface = term.pronunciation = term.lemmaReading = kana;
        term.lemma = word;
        term.pos = L"名詞";
        term.canTakeSuru = parsed.size() == 1 && parsed[0].canTakeSuru;
        return true;
    }

    static void RestoreSplitTerms(std::vector<MecabMorpheme>& parts, const SkkDictionary& skk,
        const MecabAnalyzer& analyzer)
    {
        for (size_t i = 0; i < parts.size(); ++i)
        {
            std::wstring span;
            for (size_t j = i; j < parts.size() && j < i + 3; ++j)
            {
                const auto& p = parts[j];
                if (p.surface.size() > 4 || skk.IsUserDictReading(p.surface)) break;
                span += p.surface;
                if (span.size() > 5) break;
                if (span.size() < 3) continue;
                const bool end = j + 1 == parts.size();
                const bool boundary = end || parts[j + 1].pos == L"助詞";
                const bool nounNext = !end && parts[j + 1].pos == L"名詞";
                const bool afterNoun = i && parts[i - 1].pos == L"名詞";
                // A match ending in 画 alone would consume the subject
                // marker in した方が (邦画) or 権限が (権原画).
                const bool image = j > i && (span == L"がめん" || span == L"がぞう" ||
                    span == L"ろくが" || span == L"どうが" || span == L"びょうが") &&
                    (boundary || nounNext || (!end && parts[j + 1].surface == L"で"));
                const bool separate = j > i && (span == L"べっと" || span == L"はべっと") &&
                    (end || parts[j + 1].pos != L"助詞");
                const bool permission = span == L"けんげん" && j > i && boundary;
                // In の配置失敗 the は belongs to 配置, whereas a topic
                // followed by a number (価格は一万円) must stay separate.
                const bool initialHa = j > i && (span == L"はいち" || span == L"はいふ") &&
                    (!i || parts[i - 1].pos == L"助詞" || afterNoun) &&
                    (boundary || nounNext || (!end && parts[j + 1].lemma == L"為る")) &&
                    (span != L"はいち" || !afterNoun || end);
                const bool action = (boundary || (!end && (parts[j + 1].surface == L"なし" ||
                    parts[j + 1].surface == L"できる"))) &&
                    (span == L"せってい" || span == L"はんてい" || span == L"しゅとく" ||
                     span == L"ていし") && (j > i || afterNoun || (i && parts[i - 1].pos == L"助詞"));
                const bool document = j > i && (span == L"ほぞん" || span == L"たいしょう" ||
                    span == L"しょうせき" || span == L"きみつ" || span == L"りれき" ||
                    span == L"たいおう" || span == L"けんげん") &&
                    (boundary || nounNext || (!end && (parts[j + 1].surface == L"なし" ||
                        parts[j + 1].lemma == L"為る")));
                const bool society = afterNoun && end && j > i && span == L"きょうかい" &&
                    parts[i - 1].surface == L"かんし";
                if (!image && !separate && !permission && !action && !initialHa && !document &&
                    !society) continue;
                const bool topic = span == L"はべっと";
                const auto termReading = topic ? span.substr(1) : span;
                MecabMorpheme term;
                if (!skk.HasDirectEntry(termReading) || skk.IsUserDictReading(span) ||
                    !ReadNounTerm(termReading, skk, analyzer, term)) continue;
                if (image && !term.lemma.starts_with(L"画") && !term.lemma.ends_with(L"画")) continue;
                if ((action || initialHa) && !term.canTakeSuru) continue;
                if (topic)
                {
                    MecabMorpheme particle;
                    particle.surface = particle.lemma = particle.lemmaReading = particle.pronunciation = L"は";
                    particle.pos = L"助詞";
                    parts[i] = std::move(particle);
                    ++i;
                }
                term.restoredSahen = term.canTakeSuru;
                parts[i] = std::move(term);
                parts.erase(parts.begin() + i + 1, parts.begin() + j + 1);
                break;
            }
        }
    }

    static void RestoreNounPairs(std::vector<MecabMorpheme>& parts, const SkkDictionary& skk,
        const MecabAnalyzer& analyzer)
    {
        // A longest prefix such as 新機種 leaves とく stranded. Require
        // dictionary evidence on both sides before moving the boundary.
        for (size_t i = 0; i + 1 < parts.size(); ++i)
        {
            if (i && parts[i - 1].pos != L"助詞" && parts[i - 1].pos != L"名詞") continue;
            std::wstring span;
            for (size_t j = i; j < parts.size() && j < i + 8; ++j)
            {
                const auto& p = parts[j];
                if (p.pos == L"助詞" && p.surface != L"か" && p.surface != L"っと" &&
                    !(p.surface == L"けん" && j > i && parts[j - 1].surface == L"し")) break;
                if (p.pos == L"助動詞" && (p.surface == L"な" ||
                    (j && parts[j - 1].pos == L"動詞"))) break;
                if (IsKanaAuxiliaryVerb(parts, j) || skk.IsUserDictReading(p.surface) ||
                    !std::all_of(p.surface.begin(), p.surface.end(),
                        [](wchar_t c) { return IsHiragana(c) || c == L'ー'; }))
                    break;
                span += p.surface;
                if (span.size() > 16) break;
                if (span.size() < 6 || j == i || skk.HasDirectEntry(span)) continue;
                if (j + 1 < parts.size() && parts[j + 1].pos != L"助詞" &&
                    parts[j + 1].pos != L"助動詞" && parts[j + 1].pos != L"動詞") continue;
                // The three-kana minimum below cannot consider 数 as a
                // suffix, so it would prefer 豪華 + 句数 over 合格 + 数.
                if (span.compare(span.size() - 2, 2, L"すう") == 0 &&
                    skk.HasDirectEntry(span.substr(0, span.size() - 2))) continue;
                bool found = false;
                // Don't turn 検索 + 欄 into 検査 + クラン or consume the
                // third noun in 安全 + 検査 + 違反.
                if (parts[i].pos == L"名詞" && parts[i].surface.size() >= 3 &&
                    skk.HasDirectEntry(parts[i].surface) &&
                    (parts[i + 1].pos == L"接尾辞" || (parts[i + 1].pos == L"名詞" &&
                     skk.HasDirectEntry(parts[i + 1].surface)))) break;
                for (size_t k = span.size() - 3; k >= 3; --k)
                {
                    const auto left = span.substr(0, k);
                    const auto right = span.substr(k);
                    if (!skk.HasDirectEntry(left) || !skk.HasDirectEntry(right)) continue;
                    if (j == i + 1 && parts[i].surface == left) break;
                    MecabMorpheme first, second;
                    if (!ReadNounTerm(left, skk, analyzer, first) || !ReadNounTerm(right, skk, analyzer, second))
                        continue;
                    parts[i] = std::move(first);
                    parts[i + 1] = std::move(second);
                    parts.erase(parts.begin() + i + 2, parts.begin() + j + 1);
                    ++i;
                    found = true;
                    break;
                }
                if (found) break;
            }
        }
    }

    static void PreferSpelling(Bunsetsu& part, const std::wstring& word)
    {
        auto& choices = part.candidates;
        const auto found = std::find(choices.begin(), choices.end(), word);
        if (found == choices.end()) choices.insert(choices.begin(), word);
        else std::rotate(choices.begin(), found, found + 1);
        part.selected = 0;
    }

    static void MergeSpelling(std::vector<Bunsetsu>& parts, size_t i, size_t j,
        const std::wstring& span, const std::wstring& original, const std::wstring& word,
        const SkkDictionary& skk, const MecabAnalyzer& analyzer)
    {
        if (j > i)
        {
            auto merged = MakeBunsetsuFromReading(span, &analyzer, &skk);
            PreferSpelling(merged, original);
            parts[i] = std::move(merged);
            parts.erase(parts.begin() + i + 1, parts.begin() + j + 1);
        }
        PreferSpelling(parts[i], word);
    }

    static std::wstring PrefixedAction(const std::wstring& span, std::wstring_view kana,
        std::wstring_view prefix, const SkkDictionary& skk, const MecabAnalyzer& analyzer)
    {
        const auto stem = span.substr(kana.size());
        if (stem.size() < 3 || skk.IsUserDictReading(stem) || skk.IsUserDictReading(span)) return {};
        auto verified = [&](const std::wstring& word) {
            if (!word.starts_with(prefix)) return false;
            const auto parsed = analyzer.Analyze(word);
            return parsed.size() == 2 && parsed[0].pos == L"接頭辞" &&
                parsed[0].lemmaReading == kana && parsed[1].canTakeSuru && parsed[1].lemmaReading == stem;
        };
        // Whole-word entries disambiguate 再試行 even though 思考
        // precedes 試行 for the standalone reading しこう.
        if (skk.HasDirectEntry(span))
        {
            auto whole = skk.Lookup(span);
            if (!whole.empty() && verified(whole.front())) return whole.front();
            return {};
        }
        // Productive 不 / 非 would also resegment 古い + ... or 比較 + ...
        // as 不 + 類... or 非 + ... without any lexical evidence.
        if (prefix == L"不" || prefix == L"非" || !skk.HasDirectEntry(stem)) return {};
        const auto nouns = skk.Lookup(stem);
        // Generated verb forms precede 依頼 in the いらい bucket.
        size_t checked = 0;
        for (const auto& noun : nouns)
        {
            if (noun.size() < 2 || !std::all_of(noun.begin(), noun.end(),
                [](wchar_t c) { return c >= L'一' && c <= L'龯'; })) continue;
            auto word = std::wstring(prefix) + noun;
            if (verified(word)) return word;
            if (++checked == 3) break;
        }
        return {};
    }

    static void RestoreSahenPrefixes(std::vector<Bunsetsu>& parts, const SkkDictionary& skk,
        const MecabAnalyzer& analyzer)
    {
        static constexpr std::pair<std::wstring_view, std::wstring_view> prefixes[] = {
            {L"み", L"未"}, {L"さい", L"再"}, {L"ひ", L"非"}, {L"ふ", L"不"}
        };
        for (size_t i = 0; i < parts.size(); ++i)
        {
            const auto& first = parts[i].reading;
            if (first.empty() || std::wstring_view(L"みさひふ").find(first.front()) == std::wstring_view::npos)
                continue;
            std::wstring span, original;
            for (size_t j = i; j < parts.size() && j < i + 5; ++j)
            {
                const auto& part = parts[j];
                if (skk.IsUserDictReading(part.reading) ||
                    (j > i && (part.reading == L"は" || part.reading == L"を" ||
                     part.reading == L"の" || part.reading == L"が" || part.reading == L"で"))) break;
                span += part.reading;
                if (span.size() > 10) break;
                original += part.Selected();
                if (span.size() < 4) continue;
                const auto prefix = std::find_if(std::begin(prefixes), std::end(prefixes),
                    [&](const auto& p) { return span.starts_with(p.first); });
                if (prefix == std::end(prefixes) || original.starts_with(prefix->second)) break;
                // Don't reinterpret an intact word (短い) as 未 + 自戒.
                if (j == i && original != span && !skk.HasDirectEntry(span)) continue;
                auto word = PrefixedAction(span, prefix->first, prefix->second, skk, analyzer);
                if (word.empty() && part.reading.size() > 2 && part.reading.ends_with(L"する"))
                {
                    word = PrefixedAction(span.substr(0, span.size() - 2), prefix->first, prefix->second, skk, analyzer);
                    if (!word.empty()) word += L"する";
                }
                if (word.empty()) continue;
                // 最終確認 can be split as さい / しゅうかく / に / ん.
                // A one-part lookahead would still select 再収穫 here.
                auto longer = span;
                auto previous = original;
                bool matched = false;
                for (size_t k = j + 1; k < parts.size() && k <= j + 2; ++k)
                {
                    if (skk.IsUserDictReading(parts[k].reading)) break;
                    longer += parts[k].reading;
                    previous += parts[k].Selected();
                    if (!skk.HasDirectEntry(longer)) continue;
                    if (skk.IsUserDictReading(longer)) break;
                    const auto whole = skk.Lookup(longer);
                    if (whole.empty() || !ReadsAs(whole.front(), longer, analyzer)) continue;
                    if (previous != whole.front())
                        MergeSpelling(parts, i, k, longer, previous, whole.front(), skk, analyzer);
                    matched = true;
                    break;
                }
                if (matched) break;
                if (j == i + 1 && first == prefix->first && parts[j].Selected() == word.substr(prefix->second.size()))
                    PreferSpelling(parts[i], std::wstring(prefix->second));
                else
                    MergeSpelling(parts, i, j, span, original, word, skk, analyzer);
                break;
            }
        }
    }

    static void RestoreNounEndings(std::vector<Bunsetsu>& parts, const SkkDictionary& skk,
        const MecabAnalyzer& analyzer)
    {
        // UniDic tags 可能 as a 形状詞 and 時 as a noun even when they
        // modify an action. 値 and 外 also attach to ordinary nouns.
        struct Ending
        {
            std::wstring_view kana, word, pos;
            bool needsSahen = true;
        };
        static constexpr Ending suffixes[] = {
            {L"ちゅう", L"中", L"接尾辞"}, {L"ずみ", L"済み", L"接尾辞"}, {L"ご", L"後", L"接尾辞"},
            {L"かのう", L"可能", L"形状詞"}, {L"ふか", L"不可", L"名詞"},
            {L"にちじ", L"日時", L"名詞"}, {L"じ", L"時", L"名詞"},
            {L"さき", L"先", L"名詞"}, {L"もと", L"元", L"名詞"},
            {L"がわ", L"側", L"名詞"}, {L"よう", L"用", L"接尾辞"},
            {L"ぶつ", L"物", L"接尾辞"}, {L"まち", L"待ち", L"名詞"},
            {L"ち", L"値", L"接尾辞", false}, {L"がい", L"外", L"接尾辞", false}
        };
        for (size_t i = 0; i < parts.size(); ++i)
        {
            std::wstring span, original;
            for (size_t j = i; j < parts.size() && j < i + 5; ++j)
            {
                const auto& part = parts[j];
                // Do not reinterpret と + 日時 as 渡日時 or the past
                // ending in した + 専用 as part of 他薦用.
                if (part.reading == L"を" || part.reading == L"の" || (j == i && part.reading == L"と") ||
                    (j == i && i && part.reading == L"た" && parts[i - 1].reading == L"し") ||
                    (part.reading == L"が" && (j + 1 == parts.size() || parts[j + 1].reading != L"わ")) ||
                    part.reading == L"は" || part.reading == L"で" ||
                    (part.reading == L"に" && (j + 1 == parts.size() || !parts[j + 1].reading.starts_with(L"ち"))) ||
                    skk.IsUserDictReading(part.reading)) break;
                span += part.reading;
                if (span.size() > 11) break;
                original += part.Selected();
                if (j + 1 < parts.size() && parts[j + 1].reading.size() > 1 &&
                    parts[j + 1].reading != L"から" && parts[j + 1].reading != L"まで" &&
                    !span.ends_with(L"ずみ") && !span.ends_with(L"かのう")) continue;
                // Match 待ち before 値, even if the remaining stem is too short.
                const auto suffix = std::find_if(std::begin(suffixes), std::end(suffixes),
                    [&](const Ending& s) { return span.ends_with(s.kana); });
                if (suffix == std::end(suffixes) || span.size() < suffix->kana.size() + 3 ||
                    skk.IsUserDictReading(span)) continue;
                const auto stem = span.substr(0, span.size() - suffix->kana.size());
                if (!skk.HasDirectEntry(stem) || skk.IsUserDictReading(stem)) continue;
                const auto hits = skk.Lookup(stem);
                if (hits.empty()) continue;
                const bool load = suffix->word == L"不可" && (hits.front() == L"運用" ||
                    hits.front() == L"計算" || hits.front() == L"処理" || hits.front() == L"通信" ||
                    hits.front() == L"作業");
                const std::wstring_view ending = load ? L"負荷" : suffix->word;
                auto word = hits.front();
                word += ending;
                if (word == original) break;
                // Preserve verb spelling before 可能 (受け付け可能).
                // Applying this to noun suffixes would displace 受付済み.
                if (ending == L"可能" && original.ends_with(ending) && original.size() > word.size())
                {
                    auto writtenStem = original.substr(0, original.size() - ending.size());
                    std::erase_if(writtenStem, IsHiragana);
                    if (writtenStem == hits.front()) break;
                }
                // Don't reinterpret an established word like 障害児 as
                // 障害時 solely because the readings happen to coincide.
                if (suffix->word != L"済み" && suffix->word != L"後" && skk.HasDirectEntry(span))
                {
                    const auto whole = skk.Lookup(span);
                    if (!whole.empty() && whole.front() != word && whole.front() == original) continue;
                }
                if (suffix->word == L"外" && !skk.HasDirectEntry(span)) continue;
                const auto parsed = analyzer.Analyze(word);
                if (parsed.size() != 2 || parsed.front().pos != L"名詞" ||
                    (suffix->needsSahen && !parsed.front().canTakeSuru) || parsed.front().lemmaReading != stem ||
                    parsed.back().pos != suffix->pos || parsed.back().surface != ending ||
                    parsed.back().lemmaReading != suffix->kana) continue;
                if (ending == L"値" && !parsed.front().canTakeSuru &&
                    !skk.HasDirectEntry(span) && parts[i].Selected() != hits.front()) continue;
                // Keep a correct boundary editable. If we have to replace
                // it, retain the old spelling alongside whole-word choices.
                const bool separate = j == i + 1 && parts[i].Selected() == hits.front() &&
                    parts[i].reading == stem;
                if (separate) PreferSpelling(parts[j], parsed.back().surface);
                else MergeSpelling(parts, i, j, span, original, word, skk, analyzer);
                break;
            }
        }
    }

    static void RestoreParticleBoundaries(std::vector<Bunsetsu>& parts, const SkkDictionary& skk,
        const MecabAnalyzer& analyzer)
    {
        // A particle can be consumed by the first kanji of a different word
        // (操作 + 海苔 + 歴). Preserve separate selectable clauses on both sides.
        for (size_t i = 0; i < parts.size(); ++i)
        {
            if (parts[i].reading.size() < 2) continue;
            std::wstring span;
            for (size_t j = i; j < parts.size() && j < i + 4; ++j)
            {
                if (skk.IsUserDictReading(parts[j].reading)) break;
                span += parts[j].reading;
                if (span.size() > 7) break;
                if (j == i || skk.IsUserDictReading(span)) continue;
                const bool particle = span == L"のりれき" || span == L"とりれき" ||
                    span == L"はじっこう" || span == L"とがめん" || span == L"のがめん" ||
                    span == L"のほぞん" || span == L"はほぞん" || span == L"をほぞん";
                const bool stem = span == L"ほぞんし" || span == L"ほぞんする" ||
                    span == L"していする" || span == L"せっていする" || span == L"ていしする";
                if (!particle && !stem) continue;
                const auto cut = particle ? 1u : span.size() - (span.ends_with(L"する") ? 2 : 1);
                const auto first = span.substr(0, cut);
                const auto second = span.substr(cut);
                MecabMorpheme term;
                if (skk.IsUserDictReading(first) || skk.IsUserDictReading(second) ||
                    !ReadNounTerm(particle ? second : first, skk, analyzer, term) ||
                    (stem && !term.canTakeSuru)) continue;
                auto a = MakeBunsetsuFromReading(first, &analyzer, &skk);
                auto b = MakeBunsetsuFromReading(second, &analyzer, &skk);
                PreferSpelling(a, particle ? first : term.lemma);
                PreferSpelling(b, particle ? term.lemma : second);
                parts[i] = std::move(a);
                parts[i + 1] = std::move(b);
                parts.erase(parts.begin() + i + 2, parts.begin() + j + 1);
                ++i;
                break;
            }
        }
    }

    static void RestoreTechnicalTerms(std::vector<Bunsetsu>& parts, const SkkDictionary& skk,
        const MecabAnalyzer& analyzer)
    {
        for (size_t i = 0; i < parts.size(); ++i)
        {
            auto& part = parts[i];
            const auto& r = part.reading;
            if (skk.IsUserDictReading(r)) continue;
            const std::wstring_view prev = i ? std::wstring_view(parts[i - 1].Selected()) : L"";
            const std::wstring_view next = i + 1 < parts.size() ? std::wstring_view(parts[i + 1].reading) : L"";
            const std::wstring_view left = i >= 2 && (prev == L"の" || prev == L"を" ||
                prev == L"が" || prev == L"は") ? parts[i - 2].Selected() : prev;
            const std::wstring_view right = next == L"の" && i + 2 < parts.size()
                ? std::wstring_view(parts[i + 2].reading) : next;
            const auto following = i + 2 < parts.size()
                ? std::wstring_view(parts[i + 2].reading) : std::wstring_view{};
            if (r == L"しょうめい" && next == L"しょ" &&
                !skk.IsUserDictReading(L"しょ") && !skk.IsUserDictReading(L"しょうめいしょ"))
            {
                const auto hits = skk.Lookup(L"しょうめいしょ");
                if (!hits.empty() && hits.front() == L"証明書")
                {
                    MergeSpelling(parts, i, i + 1, L"しょうめいしょ",
                        part.Selected() + parts[i + 1].Selected(), hits.front(), skk, analyzer);
                    continue;
                }
            }
            if (r == L"なし" && (prev == L"証明書" || prev == L"権限" ||
                prev == L"要求" || prev == L"該当" || prev == L"設定" || prev == L"制限"))
                PreferSpelling(part, L"なし");
            if (r == L"じこ" && next == L"ぶっけん" && !skk.IsUserDictReading(L"じこぶっけん") &&
                !skk.IsUserDictReading(L"ぶっけん") && parts[i + 1].Selected() == L"物件")
            {
                const auto hits = skk.Lookup(L"じこぶっけん");
                if (!hits.empty() && hits.front() == L"事故物件") PreferSpelling(part, L"事故");
            }
            if (r == L"がめん" && part.Selected() == r &&
                (next.empty() || next == L"の" || next == L"と" || next == L"に" ||
                 next == L"で" || next == L"を" || next == L"は" || next == L"けいゆ"))
                PreferSpelling(part, L"画面");
            if (r == L"もぎ" && (next == L"しょうめい" || next == L"しょうめいしょ" ||
                next == L"よやく" || next == L"うけつけ" || next == L"いらい" ||
                next == L"よう" || next == L"きみつ"))
                PreferSpelling(part, L"模擬");
            if (r == L"いらい" && (prev == L"模擬" || prev == L"レビュー" ||
                prev == L"改善" || prev == L"審査" || prev == L"着手" || prev == L"修正"))
                PreferSpelling(part, L"依頼");
            if (next == L"か" && !skk.IsUserDictReading(L"か") && r.size() >= 2 &&
                (following == L"する" || following == L"し" || following == L"さ" ||
                 following == L"され" || following == L"の" || following == L"は" ||
                 following == L"しけん" || following == L"せいこう" ||
                 (following.empty() && prev == L"を") ||
                 (following == L"を" && prev != L"が" && prev != L"は")))
            {
                // A dictionary hit alone would turn questions like 本当か into a compound.
                const auto span = r + L"か";
                const auto word = part.Selected() + L"化";
                const auto words = skk.Lookup(span);
                if (!skk.IsUserDictReading(span) && !words.empty() && words.front() == word)
                {
                    MergeSpelling(parts, i, i + 1, span, part.Selected() + parts[i + 1].Selected(),
                        word, skk, analyzer);
                    continue;
                }
            }
            if (r == L"びょう" && (prev == L"ミリ" || next == L"いじょう" ||
                next == L"いか" || next == L"いない" || next == L"かんかく" ||
                next == L"ごと" || next == L"みまん" || next == L"まつ" ||
                (next == L"で" && (following == L"しゅうりょう" || following == L"かんりょう" ||
                    following == L"まんりょう" || following == L"うちきる" || following == L"しっぱい"))))
                PreferSpelling(part, L"秒");
            if (r == L"びょう" && next == L"い" && following == L"ない" &&
                !skk.IsUserDictReading(L"い") && !skk.IsUserDictReading(L"ない") &&
                !skk.IsUserDictReading(L"いない"))
            {
                PreferSpelling(part, L"秒");
                MergeSpelling(parts, i + 1, i + 2, L"いない",
                    parts[i + 1].Selected() + parts[i + 2].Selected(), L"以内", skk, analyzer);
                continue;
            }
            if (r == L"かえす" && part.Selected() == L"孵す" && prev == L"を" &&
                !left.ends_with(L"卵") && !left.ends_with(L"玉子") && !left.ends_with(L"ひな") &&
                !left.ends_with(L"雛") && !left.ends_with(L"たまご"))
                PreferSpelling(part, L"返す");
            if (r == L"しこう" && prev != L"を" &&
                (prev == L"同一" || prev == L"最終" || prev == L"追加" || prev == L"独立" ||
                 prev == L"新しい" || prev == L"同じ" || prev == L"有効" || prev == L"実機" ||
                 right == L"ばんごう" || right == L"りれき" || right == L"しきべつ" ||
                 right == L"けっか" || right == L"しゅうりょう" || right == L"りょういき" ||
                 right == L"きろく" || right == L"せいこう" || right == L"しっぱい" ||
                 right == L"じょうげん" || right == L"ごと" || right == L"かいすう"))
                PreferSpelling(part, L"試行");
            if (r == L"だいちょう" && (left == L"タグ" || left == L"運用" || left == L"予算" ||
                left == L"管理" || left == L"旧版" || left == L"回収" || left == L"署名済み" ||
                right == L"こうしん" || right == L"せってい" || right == L"はん" ||
                right == L"きろく" || right == L"ざんだか" || right == L"ふくげん" ||
                (next == L"を" && i + 2 < parts.size() && (parts[i + 2].reading == L"こうしん" ||
                    parts[i + 2].reading == L"へんこう" || parts[i + 2].reading == L"ひく"))))
                PreferSpelling(part, L"台帳");
            if (r == L"しっこう" && (left == L"権限" || left == L"任期" || left == L"認証" ||
                left == L"承認" || left == L"証明書" || left == L"キー" || left == L"ログイン" ||
                left == L"メンバー" || left == L"トークン" || left == L"提案" ||
                right == L"じこく" || right == L"はんてい" || right == L"いちらん"))
                PreferSpelling(part, L"失効");
            if (r == L"こうしん" && (left == L"台帳" || left == L"記録" || left == L"設定" ||
                left == L"課題" || left == L"キー" || left == L"状況" || left == L"タグ" ||
                right == L"ばんごう" || right == L"ぜんご" || right == L"たいしょう"))
                PreferSpelling(part, L"更新");
        }
    }

    static std::wstring_view ContextualNoun(const std::vector<Bunsetsu>& preceding,
        std::wstring_view surface, std::wstring_view next)
    {
        const std::wstring_view prev = preceding.empty() ? std::wstring_view{} : preceding.back().Selected();
        if (surface == L"あたい" && prev == L"の") return L"値";
        if (surface == L"それぞれ") return surface;
        if (surface == L"すべて" && !next.empty() && (prev == L"が" || prev == L"を" || prev == L"は" ||
            next == L"の" || next == L"で" || next == L"が")) return surface;
        if (surface == L"しょうごう" && (prev == L"内容" || prev == L"独立" || prev == L"読み取り" ||
            next == L"ぜんたい" || next == L"でーた" || next == L"ご")) return L"照合";
        if (surface == L"しょうごう" && prev == L"の" && preceding.size() >= 2)
        {
            const auto& noun = preceding[preceding.size() - 2].Selected();
            if (noun == L"請求" || noun == L"結果" || noun == L"検体" || noun == L"ファイル" ||
                noun == L"実費" || noun == L"項目" || noun == L"判定" || noun == L"引数" ||
                noun == L"セット" || noun == L"後" || noun == L"と") return L"照合";
        }
        if (surface == L"あと" && (prev == L"た" || prev == L"だ") &&
            (next.empty() || next == L"に" || next == L"で" || next == L"の")) return L"後";
        if (surface == L"じゅん" && (prev == L"の" || next == L"に" || next == L"で" ||
            prev == L"古い" || prev == L"新しい" || prev == L"統合")) return L"順";
        if (surface == L"いらい" && (prev == L"の" || prev == L"を" || next == L"を" ||
            prev == L"手動" || prev == L"再" || prev == L"確認" ||
            next == L"する" || next == L"し")) return L"依頼";
        if (surface == L"まち" && (prev == L"確認" || prev == L"承認" || prev == L"処理" ||
            prev == L"反映" || prev == L"削除" || prev == L"判断" || prev == L"決定" ||
            prev == L"分類" || prev == L"レビュー" || prev == L"終了" || next == L"けんすう")) return L"待ち";
        if (surface == L"もぎ" && (next == L"かんきょう" || next == L"おうとう" ||
            next == L"しょり" || next == L"かんし" || next == L"しけん" || next == L"ろくが" ||
            next == L"かくにん" || next == L"そうしん" || next == L"し" || next == L"する")) return L"模擬";
        if (surface == L"しょうかい" && (prev == L"履歴" || prev == L"結果" || prev == L"状態" ||
            prev == L"残高" || prev == L"残存" || next == L"しょり")) return L"照会";
        if (surface == L"しょうごう" && (prev == L"資源" || prev == L"配布" || prev == L"キー" ||
            prev == L"再" || next == L"でき" || next == L"りょういき" || next == L"ち")) return L"照合";
        // Changing the global preference for こうしん would displace
        // 亢進 in medical text. Use the neighbouring clause as evidence.
        if (surface == L"こうしん")
        {
            if (next == L"まえ" || next == L"きょうごう" || next == L"かくにん") return L"更新";
            if (preceding.size() < 2) return {};
            const auto& particle = preceding.back().reading;
            const auto& noun = preceding[preceding.size() - 2].Selected();
            if ((particle == L"の" || particle == L"に") &&
                (noun == L"証明書" || noun == L"設定" || noun == L"環境" ||
                 noun == L"情報" || noun == L"最新" || noun == L"記録")) return L"更新";
        }
        if (surface == L"しょうごう" &&
            ((!preceding.empty() && preceding.back().reading == L"を") ||
             next == L"けっか" || next == L"たいしょう" || next == L"ふぁいる"))
            return L"照合";
        if (surface == L"ふくごう" && (next == L"し" || next == L"する"))
        {
            size_t end = preceding.size();
            if (end && preceding.back().Selected() == L"再度") --end;
            if (end >= 2 && preceding[end - 1].reading == L"を")
            {
                const auto& object = preceding[end - 2].Selected();
                if (object == L"フレーム" || object == L"映像" || object == L"音声") return L"復号";
            }
        }
        return {};
    }

    struct TechnicalWord
    {
        std::wstring_view kana, text;
        int cost;
        unsigned short pos, left, right;
        // The first pass requires five observations. Less frequent words
        // need a complete path with contextual support.
        constexpr bool frequent() const { return cost <= 1039; }
    };

    static constexpr TechnicalWord technicalWords[] = {
#include "technical_lexicon.inc"
    };

    static bool HasTechnicalSpelling(std::wstring_view text)
    {
        static const auto vocabulary = [] {
            std::unordered_set<std::wstring_view> words;
            for (const auto& term : technicalWords)
                if (term.frequent()) words.insert(term.text);
            return words;
        }();
        std::vector<bool> found(text.size() + 1);
        found[0] = true;
        for (size_t i = 0; i < text.size(); ++i)
            if (found[i])
                for (size_t j = i + 1; j <= text.size() && j <= i + 12; ++j)
                    if (vocabulary.contains(text.substr(i, j - i))) found[j] = true;
        return found.back();
    }

    static void ApplyTechnicalWords(std::vector<Bunsetsu>& parts,
        const std::vector<const TechnicalWord*>& words, const SkkDictionary& skk,
        const MecabAnalyzer& analyzer);

    static void RepairTechnicalSplit(std::vector<Bunsetsu>& parts, const std::wstring& reading,
        const SkkDictionary& skk, const MecabAnalyzer& analyzer)
    {
        if (parts.size() < 2 || reading.size() < 4 || reading.size() > 64 ||
            !std::all_of(reading.begin(), reading.end(), [](wchar_t c) { return IsHiragana(c) || c == L'ー'; }) ||
            skk.IsUserDictReading(reading)) return;
        std::wstring original, joined;
        for (const auto& part : parts)
        {
            if (skk.IsUserDictReading(part.reading)) return;
            joined += part.reading;
            original += part.Selected();
        }
        if (joined != reading || HasTechnicalSpelling(original)) return;

        // A cheap fragmented path can otherwise win by adding frequent particles.
        // Each cost includes a word boundary penalty in addition to -log(frequency).
        struct Step { int cost = INT_MAX; const TechnicalWord* word = nullptr; };
        std::vector<Step> path(reading.size() + 1);
        path[0].cost = 0;
        const std::wstring_view kana(reading);
        for (size_t i = 0; i < kana.size(); ++i)
        {
            if (path[i].cost == INT_MAX) continue;
            for (size_t j = i + 1; j <= kana.size() && j <= i + 12; ++j)
            {
                const auto key = kana.substr(i, j - i);
                auto it = std::lower_bound(std::begin(technicalWords), std::end(technicalWords), key,
                    [](const TechnicalWord& term, std::wstring_view k) { return term.kana < k; });
                for (; it != std::end(technicalWords) && it->kana == key; ++it)
                {
                    if (!it->frequent()) continue;
                    const int cost = path[i].cost + it->cost;
                    if (cost < path[j].cost) path[j] = {cost, it};
                }
            }
        }
        constexpr unsigned noun = 1, suffix = 4, auxiliary = 8, prefix = 16, particle = 32;
        std::vector<const TechnicalWord*> words;
        bool compound = false;
        for (size_t end = kana.size(); end; )
        {
            const auto* w = path[end].word;
            if (!w || w->text == L"ん" || (w->kana.size() == 1 && w->cost > 800 &&
                !(w->pos & (suffix | auxiliary | prefix | particle)))) return;
            if (!words.empty() && (!(w->right & words.back()->pos) || !(words.back()->left & w->pos))) return;
            if (w->pos == noun && w->text.size() >= 2) compound = true;
            words.push_back(w);
            end -= w->kana.size();
        }
        if (!compound || words.size() < 2 || words.back()->pos == suffix ||
            (words.size() == 2 && (words.front()->text.size() < 2 || words.back()->text.size() < 2))) return;
        std::reverse(words.begin(), words.end());
        std::wstring proposed;
        for (auto* word : words)
        {
            if (skk.IsUserDictReading(std::wstring(word->kana))) return;
            proposed += word->text;
        }

        // A change of homophone or okurigana alone is not evidence of a broken boundary.
        auto shape = [](std::wstring text) {
            for (auto& c : text) if (c >= L'一' && c <= L'龯') c = L'漢';
            return text;
        };
        auto katakana = [](wchar_t c) { return c >= L'ァ' && c <= L'ヶ'; };
        if (shape(original) == shape(proposed) ||
            std::count_if(original.begin(), original.end(), katakana) >
            std::count_if(proposed.begin(), proposed.end(), katakana)) return;
        size_t at = 0;
        for (auto c : proposed)
        {
            if (IsHiragana(c)) continue;
            at = original.find(c, at);
            if (at == std::wstring::npos) break;
            ++at;
        }
        if (at != std::wstring::npos) return;

        // A domain dictionary may know 渡し but not 私. Keep established
        // kanji on unchanged boundaries, even when the domain reading is more frequent.
        auto kanji = [](wchar_t c) { return c >= L'一' && c <= L'龯'; };
        size_t offset = 0, end = 0, index = 0;
        bool danglingNasal = false;
        for (const auto& part : parts)
        {
            while (index < words.size() && end < offset) end += words[index++]->kana.size();
            const auto& text = part.Selected();
            // Splitting a two-kana noun into isolated morae loses its
            // alternative spellings, even when the first choice was wrong.
            if (index < words.size() && end == offset && part.reading.size() == 2 &&
                words[index]->kana.size() == 1 && text.size() >= 2 &&
                std::all_of(text.begin(), text.end(), kanji)) return;
            if (index < words.size() && end == offset && part.reading == words[index]->kana &&
                text != words[index]->text && std::all_of(text.begin(), text.end(), kanji)) return;
            // A stranded ん can mark a false boundary even before a valid
            // noun (は + ん + 以外 instead of 範囲 + 外).
            if (!danglingNasal && text.size() >= 2 && std::all_of(text.begin(), text.end(), kanji) &&
                proposed.find(text) == std::wstring::npos && HasTechnicalSpelling(text)) return;
            danglingNasal = part.reading == L"ん" && text == L"ん";
            offset += part.reading.size();
        }

        ApplyTechnicalWords(parts, words, skk, analyzer);
    }

    static void ApplyTechnicalWords(std::vector<Bunsetsu>& parts,
        const std::vector<const TechnicalWord*>& words, const SkkDictionary& skk,
        const MecabAnalyzer& analyzer)
    {
        std::vector<Bunsetsu> replacement;
        size_t pos = 0, old = 0, start = 0;
        for (auto* word : words)
        {
            while (old < parts.size() && start < pos) start += parts[old++].reading.size();
            const bool same = old < parts.size() && start == pos && parts[old].reading == word->kana;
            auto part = same ? std::move(parts[old]) :
                MakeBunsetsuFromReading(std::wstring(word->kana), &analyzer, &skk);
            if (same) { start += word->kana.size(); ++old; }
            PreferSpelling(part, std::wstring(word->text));
            replacement.push_back(std::move(part));
            pos += word->kana.size();
        }
        parts.swap(replacement);
    }

    struct Connection
    {
        unsigned short first, second, bonus;
    };
    static constexpr Connection connections[] = {
#include "technical_connections.inc"
    };
    static_assert(std::size(technicalWords) < USHRT_MAX);
    static constexpr TechnicalWord domainWords[] = {
#include "domain_lexicon.inc"
    };
    static constexpr Connection domainConnections[] = {
#include "domain_connections.inc"
    };
    static_assert(std::size(domainWords) < USHRT_MAX);
    struct Lexicon {
        std::span<const TechnicalWord> terms;
        std::span<const Connection> links;
        bool softConnections = false;
    };
    static constexpr Lexicon standard{technicalWords, connections}, domain{domainWords, domainConnections, true};

    static int ConnectionBonus(const TechnicalWord& a, const TechnicalWord& b, bool expanded = false,
        const Lexicon& lex = standard)
    {
        const auto x = &a - lex.terms.data();
        const auto y = &b - lex.terms.data();
        const auto hit = std::lower_bound(lex.links.begin(), lex.links.end(), y,
            [x](const Connection& c, auto target) {
                return c.first < x || (c.first == x && c.second < target);
            });
        if (hit == lex.links.end() || hit->first != x || hit->second != y) return 0;
        return expanded || hit->bonus > 80 ? hit->bonus : 0;
    }

    static constexpr TechnicalWord editorialWords[] = {
#include "editorial_lexicon.inc"
    };

    static std::vector<const TechnicalWord*> ConnectedWords(std::wstring_view kana, bool expanded = false,
        const Lexicon& lex = standard, bool editorial = false)
    {
        // Different last words at the same offset have different continuation
        // costs. Only paths ending with the very same word can be collapsed.
        struct State
        {
            const TechnicalWord* word;
            int cost;
            const State* previous;
            bool supplemental = false;
        };
        std::vector<std::vector<State>> paths(kana.size() + 1);
        paths[0].push_back({nullptr, 0, nullptr});
        for (size_t i = 0; i < kana.size(); ++i)
        {
            if (paths[i].empty()) continue;
            for (size_t j = i + 1; j <= kana.size() && j <= i + 12; ++j)
            {
                const auto key = kana.substr(i, j - i);
                auto extend = [&](std::span<const TechnicalWord> terms, bool supplemental) {
                    auto w = std::lower_bound(terms.begin(), terms.end(), key,
                        [](const TechnicalWord& term, std::wstring_view k) { return term.kana < k; });
                    for (; w != terms.end() && w->kana == key; ++w)
                    {
                        if (!expanded && !w->frequent()) continue;
                        State best{&*w, INT_MAX, nullptr};
                        for (const auto& prior : paths[i])
                        {
                            const auto* prev = prior.word;
                            const bool forward = !prev || (prev->right & w->pos);
                            const bool backward = !prev || (w->left & prev->pos);
                            if (!lex.softConnections && (!forward || !backward) && (!expanded || (!forward && !backward))) continue;
                            // A one-sided POS observation must cost more than the largest pair bonus.
                            const int penalty = lex.softConnections
                                ? ((!prev && (w->pos == 4 || w->pos == 8)) ? 600 : 100 * (!forward + !backward))
                                : (forward != backward ? 360 : 0);
                            const int cost = prior.cost + w->cost + penalty
                                - (prev && !supplemental && !prior.supplemental ? ConnectionBonus(*prev, *w, expanded, lex) : 0);
                            if (cost < best.cost) best = {&*w, cost, &prior, supplemental};
                        }
                        // Earlier buckets never grow again, so predecessor pointers remain valid.
                        if (best.previous) paths[j].push_back(best);
                    }
                };
                extend(lex.terms, false);
                if (editorial) extend(editorialWords, true);
            }
        }
        const auto& last = paths.back();
        if (last.empty()) return {};
        const auto best = std::min_element(last.begin(), last.end(),
            [](const State& a, const State& b) { return a.cost < b.cost; });
        std::vector<const TechnicalWord*> result;
        for (const auto* step = &*best; step->word; step = step->previous) result.push_back(step->word);
        std::reverse(result.begin(), result.end());
        return result;
    }

    static void RankConnectedWords(std::vector<Bunsetsu>& parts, const std::wstring& reading,
        const SkkDictionary& skk, const MecabAnalyzer& analyzer)
    {
        if (parts.size() < 2 || reading.size() < 4 || reading.size() > 64 ||
            skk.IsUserDictReading(reading)) return;
        std::wstring original, joined;
        for (const auto& part : parts)
        {
            if (skk.IsUserDictReading(part.reading)) return;
            joined += part.reading;
            original += part.Selected();
        }
        if (joined != reading || HasTechnicalSpelling(original)) return;
        const auto words = ConnectedWords(reading);
        constexpr unsigned noun = 1, verb = 2, suffix = 4, prefix = 16;
        if (words.size() < 2 || words.front()->pos == suffix || words.back()->pos == prefix) return;

        std::wstring proposed;
        std::vector<bool> supported(words.size());
        int nouns = 0;
        bool compound = false;
        for (size_t i = 0; i < words.size(); ++i)
        {
            const auto& w = *words[i];
            if (w.text == L"ん" || skk.IsUserDictReading(std::wstring(w.kana))) return;
            if (w.pos == noun)
            {
                ++nouns;
                compound |= w.text.size() >= 2;
            }
            if (i && ConnectionBonus(*words[i - 1], w)) supported[i - 1] = supported[i] = true;
            proposed += w.text;
        }
        if (!compound || std::none_of(supported.begin(), supported.end(), [](bool x) { return x; })) return;
        auto strip = [](std::wstring text) {
            std::erase_if(text, IsHiragana);
            return text;
        };
        auto katakana = [](wchar_t c) { return c >= L'ァ' && c <= L'ヶ'; };
        if (strip(original) == strip(proposed) || std::count_if(original.begin(), original.end(), katakana) >
            std::count_if(proposed.begin(), proposed.end(), katakana)) return;

        // Do not displace an ordinary homophone based on frequency alone.
        auto shape = [](std::wstring text) {
            for (auto& c : text) if (c >= L'一' && c <= L'龯') c = L'漢';
            return text;
        };
        const bool homophones = shape(original) == shape(proposed);
        auto kanji = [](wchar_t c) { return c >= L'一' && c <= L'龯'; };
        size_t start = 0, cursor = 0, token = 0;
        for (const auto& part : parts)
        {
            while (token < words.size() && cursor < start) cursor += words[token++]->kana.size();
            const auto& text = part.Selected();
            if (token < words.size() && cursor == start &&
                std::all_of(text.begin(), text.end(), kanji))
            {
                const auto& w = *words[token];
                if (part.reading == w.kana && w.text != text && w.pos == verb) return;
                if (text.size() >= 2 && w.kana.size() == 1 && part.reading.size() > 1) return;
            }
            if (!homophones && text.size() >= 2 && std::all_of(text.begin(), text.end(), kanji) &&
                proposed.find(text) == std::wstring::npos && HasTechnicalSpelling(text)) return;
            start += part.reading.size();
        }
        size_t offset = 0;
        for (size_t i = 0; i < words.size(); ++i)
        {
            const auto& w = *words[i];
            if (w.kana.size() == 1 && (w.pos == noun || w.pos == verb) && !supported[i]) return;
            if (homophones)
            {
                const auto old = std::wstring_view(original).substr(offset, w.text.size());
                // A frequent particle like の does not distinguish 台帳の検査 from 大腸の検査.
                const bool lexical =
                    (i && (words[i - 1]->pos & (noun | prefix)) && ConnectionBonus(*words[i - 1], w)) ||
                    (i + 1 < words.size() && (words[i + 1]->pos & (noun | suffix | verb)) &&
                        ConnectionBonus(w, *words[i + 1]));
                if (old != w.text && (nouns < 2 || w.pos != noun || !supported[i] ||
                    (old.size() > 1 && !lexical) ||
                    (i && old.size() == 1) || HasTechnicalSpelling(old))) return;
            }
            offset += w.text.size();
        }
        ApplyTechnicalWords(parts, words, skk, analyzer);
    }

    static void RestoreMeetingBoundary(std::vector<Bunsetsu>& parts, const SkkDictionary& skk,
        const MecabAnalyzer& analyzer)
    {
        if (parts.size() < 3 || parts[0].reading != L"か" || parts[1].reading != L"いぎ" ||
            parts[2].reading != L"の" || skk.IsUserDictReading(L"か") ||
            skk.IsUserDictReading(L"いぎ") || skk.IsUserDictReading(L"かいぎ")) return;
        const auto hits = skk.Lookup(L"かいぎ");
        if (!hits.empty() && hits.front() == L"会議")
            MergeSpelling(parts, 0, 1, L"かいぎ", parts[0].Selected() + parts[1].Selected(),
                hits.front(), skk, analyzer);
    }

    static bool HasWordPath(std::wstring_view reading, std::wstring_view text, const Lexicon& lex = standard)
    {
        // Surface-only matches can describe a different reading. Match both
        // offsets so that e.g. a single kana cannot absorb the following noun.
        std::vector<std::vector<size_t>> offsets(reading.size() + 1);
        offsets.front().push_back(0);
        for (size_t i = 0; i < reading.size(); ++i)
        {
            if (offsets[i].empty()) continue;
            for (size_t j = i + 1; j <= reading.size() && j <= i + 12; ++j)
            {
                const auto key = reading.substr(i, j - i);
                auto w = std::lower_bound(lex.terms.begin(), lex.terms.end(), key,
                    [](const TechnicalWord& term, std::wstring_view k) { return term.kana < k; });
                for (; w != lex.terms.end() && w->kana == key; ++w)
                {
                    for (auto offset : offsets[i])
                    {
                        if (!text.substr(offset).starts_with(w->text)) continue;
                        const size_t next = offset + w->text.size();
                        if (std::find(offsets[j].begin(), offsets[j].end(), next) == offsets[j].end())
                            offsets[j].push_back(next);
                    }
                }
            }
        }
        return std::find(offsets.back().begin(), offsets.back().end(), text.size()) != offsets.back().end();
    }

    static void RankContextPath(std::vector<Bunsetsu>& parts, const std::wstring& reading,
        const SkkDictionary& skk, const MecabAnalyzer& analyzer)
    {
        if (parts.size() < 2 || reading.size() < 4 || reading.size() > 64 ||
            skk.IsUserDictReading(reading)) return;
        std::wstring original, joined;
        for (const auto& part : parts)
        {
            if (skk.IsUserDictReading(part.reading)) return;
            joined += part.reading;
            original += part.Selected();
        }
        if (joined != reading) return;
        const auto words = ConnectedWords(reading, true);
        constexpr unsigned noun = 1, verb = 2, suffix = 4, prefix = 16, adjectival = 64;
        if (words.size() < 2 || words.front()->pos == suffix || words.back()->pos == prefix) return;

        std::wstring proposed;
        size_t nouns = 0;
        bool lexical = false, evidence = false, observedPair = false, shortStem = false, newTerm = false;
        bool weakHomophone = false;
        size_t gaps = 0;
        auto kanji = [](wchar_t c) { return c >= L'一' && c <= L'龯'; };
        for (size_t i = 0; i < words.size(); ++i)
        {
            const auto& w = *words[i];
            if (w.text == L"ん" || skk.IsUserDictReading(std::wstring(w.kana))) return;
            const bool linked = (i && ConnectionBonus(*words[i - 1], w, true)) ||
                (i + 1 < words.size() && ConnectionBonus(w, *words[i + 1], true));
            const bool novel = original.find(w.text) == std::wstring::npos;
            if (i && (!(words[i-1]->right & w.pos) || !(w.left & words[i-1]->pos))) ++gaps;
            observedPair |= linked;
            shortStem |= w.kana.size() == 1 && (w.pos & (noun | verb | prefix));
            newTerm |= novel && w.pos == noun && w.kana.size() >= 3 && w.text.size() >= 2 &&
                std::all_of(w.text.begin(), w.text.end(), [kanji](wchar_t c) {
                    return kanji(c) || (c >= L'ァ' && c <= L'ー');
                });
            if (w.kana.size() == 1 && (w.pos & (noun | verb)) && !linked && novel) return;
            lexical |= w.kana.size() >= 3 && (w.pos & (noun | verb | adjectival));
            if (w.pos == noun)
            {
                weakHomophone |= novel && !linked && w.cost >= 1039;
                ++nouns;
                evidence |= novel && (original.find(w.kana) != std::wstring::npos ||
                    (linked && w.text.size() >= 2 && std::all_of(w.text.begin(), w.text.end(), kanji)));
            }
            proposed += w.text;
        }
        if (!lexical || proposed == original || gaps > 1 || (gaps && shortStem)) return;
        if ((gaps || !evidence) && HasWordPath(reading, original)) return;

        // Protect established loanwords and okurigana from a more common
        // abbreviated spelling, and keep quantity comparisons unambiguous.
        auto strip = [](std::wstring s) { std::erase_if(s, IsHiragana); return s; };
        if (strip(proposed).find_first_not_of(strip(original)) == std::wstring::npos) return;
        // Without both kinds of evidence, only recover text left in kana.
        if (gaps && (!observedPair || !newTerm) &&
            ((!observedPair && !newTerm) || strip(proposed).size() <= strip(original).size())) return;
        // Two unrelated nouns can consume a verb and its auxiliary across a boundary.
        if (!observedPair && nouns == words.size() && original.size() >= 2 &&
            (original.ends_with(L"し") || IsShadowedAuxiliary(original.substr(original.size() - 2)))) return;
        for (size_t i = 0; i < original.size();)
        {
            const size_t start = i;
            while (i < original.size() && original[i] >= L'ァ' && original[i] <= L'ー') ++i;
            if (i - start >= 3 && proposed.find(original.substr(start, i - start)) == std::wstring::npos) return;
            if (i == start) ++i;
        }
        for (auto marker : {L"以上", L"以下", L"以内", L"以外", L"前回", L"今回", L"次回"})
            if (original.find(marker) != std::wstring::npos && proposed.find(marker) == std::wstring::npos) return;
        if (original.starts_with(L"どの") && !proposed.starts_with(L"どの")) return;
        auto shape = [kanji](std::wstring text) {
            for (auto& c : text) if (kanji(c)) c = L'漢';
            return text;
        };
        if (shape(original) == shape(proposed) && (nouns < 2 || (gaps && weakHomophone) ||
            (words.size() <= 3 && shortStem) ||
            (words.size() == 3 && words[1]->text == L"の" && !original.starts_with(words[0]->text)))) return;

        size_t token = 0, cursor = 0, start = 0;
        for (const auto& part : parts)
        {
            while (token < words.size() && cursor < start) cursor += words[token++]->kana.size();
            const auto& old = part.Selected();
            if (token < words.size() && cursor == start && old != words[token]->text &&
                std::any_of(old.begin(), old.end(), kanji))
            {
                const auto& w = *words[token];
                if (part.reading == w.kana && w.pos == verb && std::all_of(old.begin(), old.end(), kanji)) return;
                if (part.reading.size() > w.kana.size() && old.size() >= 2 &&
                    (w.kana.size() == 1 || old.ends_with(L"さ") ||
                     (w.text.size() == 1 && std::all_of(old.begin(), old.end(), kanji) &&
                      (token + 1 >= words.size() || !ConnectionBonus(w, *words[token + 1], true))))) return;
            }
            start += part.reading.size();
        }
        ApplyTechnicalWords(parts, words, skk, analyzer);
    }

    static void RankDomainWords(std::vector<Bunsetsu>& parts, const std::wstring& reading,
        const SkkDictionary& skk, const MecabAnalyzer& analyzer)
    {
        if (parts.empty() || reading.size() < 4 || reading.size() > 64 || skk.IsUserDictReading(reading)) return;
        std::wstring old, joined;
        for (const auto& part : parts)
        {
            if (skk.IsUserDictReading(part.reading)) return;
            joined += part.reading;
            old += part.Selected();
        }
        if (joined != reading || old.size() < 4 || old.starts_with(L"私の") ||
            old.starts_with(L"今日") || old.starts_with(L"日本語")) return;
        for (auto ending : {L"っている", L"ってる", L"ないと", L"ます", L"ました", L"につき"})
            if (old.ends_with(ending)) return;
        const auto words = ConnectedWords(reading, true, domain);
        if (words.size() < 2) return;
        constexpr unsigned noun = 1, verb = 2, suffix = 4, auxiliary = 8, prefix = 16, particle = 32, adjectival = 64;
        const auto& first = *words.front();
        const auto linked = [&](size_t i) {
            return ConnectionBonus(*words[i], *words[i + 1], true, domain) != 0;
        };
        if (first.pos == auxiliary && !old.starts_with(first.text)) return;
        if (!linked(0) && first.text.size() == 1 && words[1]->text.size() == 1 &&
            !(first.pos & (auxiliary | particle)) && old.find(first.text) == std::wstring::npos &&
            !old.starts_with(first.kana)) return;
        if (words.size() == 2 && !linked(0) && (old.ends_with(L"し") || old.ends_with(L"たい") ||
            old.ends_with(L"ます") || old.ends_with(L"ず"))) return;

        bool term = false, evidence = false, shortNoun = false, dominantSpelling = false;
        std::wstring proposed;
        for (size_t i = 0; i < words.size(); ++i)
        {
            const auto& w = *words[i];
            if (w.text == L"ん") return;
            const bool unit = w.text.size() == 1 &&
                std::wstring_view(L"件秒回日社行名版").find(w.text) != std::wstring_view::npos;
            term |= (w.text.size() >= 2 || (unit && first.pos != verb)) && (w.pos & (noun | adjectival));
            shortNoun |= w.pos == noun && w.kana.size() == 1;
            proposed += w.text;
            if (old.find(w.text) != std::wstring::npos) continue;
            // A cheap noun must not absorb part of the next word to invent a suffix (境界 + 着).
            if (w.pos == suffix && w.kana.size() == 1 &&
                (!i || (!(w.left & words[i - 1]->pos) && !linked(i - 1)))) return;
            if (w.pos == prefix && i + 1 < words.size() &&
                (words[i + 1]->pos & (particle | auxiliary | verb)) && !linked(i)) return;
            if (i && w.pos == particle && words[i - 1]->text == w.text && !linked(i - 1)) return;
            const bool pair = (i && linked(i - 1)) || (i + 1 < words.size() && linked(i));
            if (w.kana.size() == 1 && (w.pos & (noun | verb | prefix)) && !pair) return;
            if (words.size() > 2 && (unit || w.text == L"票" || w.text == L"両" || w.text == L"人手"))
                evidence = true;
            if (w.pos == noun && w.text.size() >= 2 && w.cost < 800 && old.find(w.kana) == std::wstring::npos)
            {
                // Only abbreviate okurigana when another documented spelling is much rarer.
                const auto begin = std::lower_bound(domain.terms.begin(), domain.terms.end(), w.kana,
                    [](const TechnicalWord& term, std::wstring_view k) { return term.kana < k; });
                for (auto alt = begin; alt != domain.terms.end() && alt->kana == w.kana; ++alt)
                    if (alt->cost > w.cost + 300 && alt->text.size() > w.text.size() &&
                        old.find(alt->text) != std::wstring::npos) dominantSpelling = true;
            }
            evidence |= old.find(w.kana) != std::wstring::npos || (w.text.size() >= 2 &&
                (pair || (w.pos == noun && w.kana.size() >= 3 &&
                    std::all_of(w.text.begin(), w.text.end(), [](auto c) { return c >= L'一' && c <= L'龯'; }))));
        }
        if (!term || proposed == old) return;
        auto shape = [](std::wstring s) {
            for (auto& c : s) if (c >= L'一' && c <= L'龯') c = L'漢';
            return s;
        };
        if (words.size() <= 3 && shape(old) == shape(proposed) &&
            (shortNoun || (words.size() == 3 && words[1]->text == L"の" && !old.starts_with(first.text)))) return;
        // Domain counts alone cannot disambiguate comparisons and grammatical particles.
        for (auto marker : {L"以上", L"以下", L"以内", L"前回", L"今回", L"次回", L"東京",
             L"どの", L"以降", L"この", L"のみ", L"ごと", L"ように", L"別々", L"は次", L"どう",
             L"てしま", L"してい", L"やすい", L"たい", L"開放", L"使用を", L"有効か"})
            if (old.find(marker) != std::wstring::npos && proposed.find(marker) == std::wstring::npos) return;
        for (size_t i = 0; i < old.size();)
        {
            size_t start = i;
            while (i < old.size() && old[i] >= L'ァ' && old[i] <= L'ー') ++i;
            if (i - start >= 4 && proposed.find(old.substr(start, i - start)) == std::wstring::npos) return;
            if (i == start) ++i;
        }
        auto strip = [](std::wstring s) { std::erase_if(s, IsHiragana); return s; };
        const auto a = strip(old), b = strip(proposed);
        if (b.size() < a.size() && b.find_first_not_of(a) == std::wstring::npos) return;
        if (a == b && old.size() > proposed.size() && !dominantSpelling) return;
        if (b.size() <= a.size() && !dominantSpelling && !evidence && HasWordPath(reading, old, domain)) return;
        for (const auto* word : words)
            if (skk.IsUserDictReading(std::wstring(word->kana))) return;
        ApplyTechnicalWords(parts, words, skk, analyzer);
    }

    static void RankEditorialWords(std::vector<Bunsetsu>& parts, const std::wstring& reading,
        const SkkDictionary& skk, const MecabAnalyzer& analyzer)
    {
        if (parts.empty() || reading.size() < 4 || reading.size() > 64 || skk.IsUserDictReading(reading)) return;
        std::wstring old, joined;
        for (const auto& part : parts)
        {
            if (skk.IsUserDictReading(part.reading)) return;
            joined += part.reading;
            old += part.Selected();
        }
        if (joined != reading || old.size() < 3 || old.find(L'、') != std::wstring::npos) return;
        for (auto start : {L"私", L"お腹", L"大切", L"静か", L"今日", L"日本語", L"回"})
            if (old.starts_with(start)) return;
        for (auto ending : {L"ってる", L"っている", L"ていきます", L"ていました", L"ないと",
            L"ておきます", L"てしまったため", L"てみる", L"てみた", L"ってた", L"ている", L"でおいた", L"ておいた", L"でくる", L"く来る", L"くくる", L"いたな", L"ていきたい"})
            if (old.ends_with(ending)) return;

        const auto words = ConnectedWords(reading, true, domain, true);
        if (words.size() < 2) return;
        const auto& first = *words.front();
        constexpr unsigned noun = 1, verb = 2, auxiliary = 8, prefix = 16, particle = 32, adjectival = 64;
        bool evidence = false, shortNoun = false;
        std::wstring proposed;
        for (const auto* w : words)
        {
            if (w->text == L"ん" || skk.IsUserDictReading(std::wstring(w->kana))) return;
            evidence |= (w->text.size() >= 2 && (w->pos & (noun | adjectival | verb))) ||
                (w->text.size() == 1 && std::wstring_view(L"円件名例後前種形目上先社版回日個語額費手次用").find(w->text) != std::wstring_view::npos);
            shortNoun |= w->pos == noun && w->kana.size() == 1;
            proposed += w->text;
        }
        if (!evidence || old == proposed || proposed.size() < 4) return;
        if (reading.starts_with(L"わたし") || reading.starts_with(L"はいって") ||
            (first.pos == verb && words[1]->pos == auxiliary && words[1]->text == L"た") ||
            (first.pos == particle && words[1]->pos == prefix && !old.starts_with(first.text))) return;
        if (first.text != L"円" && first.text.size() == 1 && (first.pos & (noun | prefix)) && words[1]->text.size() == 1 &&
            !old.starts_with(first.kana) && old.find(first.text) == std::wstring::npos) return;
        if (words.size() == 3 && words[1]->text == L"の" && !old.starts_with(first.text) &&
            old.ends_with(L"の" + std::wstring(words[2]->text)) && first.pos == noun && first.text.size() == 2 && first.text != L"期限" && first.text != L"人手") return;

        auto kanji = [](wchar_t c) { return L'一' <= c && c <= L'龯'; };
        auto written = [&](wchar_t c) { return kanji(c) || (L'ァ' <= c && c <= L'ヶ'); };
        if (words.size() <= 3 && shortNoun && std::ranges::equal(old, proposed,
            [&](wchar_t x, wchar_t y) { return x == y || (kanji(x) && kanji(y)); })) return;
        if ((std::ranges::none_of(proposed, written) && old.find(L"出来") == old.npos) ||
            (std::ranges::none_of(old, written) && proposed.find(L"基づ") == proposed.npos)) return;
        if (std::ranges::all_of(old, kanji) && std::ranges::any_of(proposed, IsHiragana) &&
            parts.size() == 1) return;
        for (size_t i = 0; i < old.size();)
        {
            const size_t j = i;
            while (i < old.size() && ((old[i] >= L'ァ' && old[i] <= L'ヶ') || old[i] == L'ー')) ++i;
            if (i - j >= 4 && proposed.find(old.substr(j, i - j)) == proposed.npos) return;
            if (i == j) ++i;
        }
        // Technical frequency alone is weak evidence against established readings and inflected forms.
        auto lost = [&](std::wstring_view term) {
            return old.find(term) != old.npos && proposed.find(term) == proposed.npos;
        };
        for (auto term : {L"負荷", L"接頭辞", L"行為", L"精度", L"入っ", L"施行", L"制度", L"てほしい",
            L"呼び出し", L"呼出元", L"書き込み", L"既に", L"兼務", L"議会", L"開け", L"発議", L"切戻し",
            L"負担", L"下の", L"選択肢", L"整数", L"配置", L"出し分け", L"組み立て", L"時まで", L"以内",
            L"のみ", L"ごと", L"次回", L"前回", L"今回", L"東京", L"日本語", L"会議", L"今日", L"やすい",
            L"解放", L"差し戻し", L"付き", L"企画", L"飛ばし", L"手入力", L"読み取り", L"別々", L"有効か",
            L"高く", L"近い", L"使用許諾", L"問い", L"下回", L"都度", L"各", L"つき", L"依頼票", L"項目名",
            L"時に", L"ときの", L"解除", L"可否", L"全て", L"検出器", L"重複", L"引き継ぎ", L"料",
            L"初めて", L"組み合わせ", L"切り替え", L"条件内", L"込み", L"下記", L"ように", L"通り",
            L"次の", L"保管庫", L"語彙", L"月予算", L"受け付けない", L"使用を", L"移行", L"見た", L"してい",
            L"初見", L"開放", L"正当", L"順番", L"債権", L"過失", L"遺産", L"石の上", L"一見", L"愛せ",
            L"利用量", L"可能量", L"たいの", L"非対応", L"猿", L"良い", L"指標", L"使用データ", L"再使用", L"建て", L"欠け", L"読み出し", L"割り当て",
            L"小さく", L"遅く", L"改訂", L"隠し", L"時の", L"ホスト内", L"正の", L"空け", L"受け入れられ", L"量",
            L"所有権", L"価格表", L"履歴表", L"単一表", L"代表", L"見込", L"偽", L"張る"})
            if (lost(term)) return;
        for (auto head : {L"この", L"どう", L"どの"})
            if (old.starts_with(head) && !proposed.starts_with(head)) return;
        if (lost(L"以上") && proposed.find(L"異常終了") == old.npos && proposed.find(L"正常") == old.npos) return;
        if (lost(L"以降") && proposed.find(L"移行") != old.npos && !old.starts_with(L"へ")) return;
        ApplyTechnicalWords(parts, words, skk, analyzer);
    }

    static void RestoreCountedAction(std::vector<Bunsetsu>& parts, const std::wstring& reading,
        const SkkDictionary& skk, const MecabAnalyzer& analyzer)
    {
        if (parts.size() < 2 || skk.IsUserDictReading(reading)) return;
        struct Number { std::wstring_view kana, text; };
        static constexpr Number numbers[] = {
            {L"いっ", L"一"}, {L"いち", L"一"}, {L"に", L"二"}, {L"さん", L"三"},
            {L"よん", L"四"}, {L"ご", L"五"}, {L"ろっ", L"六"}, {L"ろく", L"六"},
            {L"なな", L"七"}, {L"はっ", L"八"}, {L"はち", L"八"}, {L"きゅう", L"九"},
            {L"じゅっ", L"十"}, {L"じゅう", L"十"}
        };
        const std::wstring_view source(reading);
        for (const auto& number : numbers)
        {
            if (!source.starts_with(number.kana)) continue;
            const auto tail = source.substr(number.kana.size());
            // Neither 一見すると nor 県を比較 supplies evidence of a counter.
            const bool items = tail.starts_with(L"けんをひょうじ") || tail.starts_with(L"けんをついか") ||
                tail.starts_with(L"けんをさくじょ") || tail.starts_with(L"けんをしょり");
            const bool times = tail.starts_with(L"かいじっこう") ||
                tail.starts_with(L"かいくりかえ");
            const bool seconds = tail.starts_with(L"びょういない") || tail.starts_with(L"びょういじょう") ||
                tail.starts_with(L"びょうごと") || tail.starts_with(L"びょうまつ");
            if (!items && !times && !seconds) continue;
            const bool geminate = number.kana.ends_with(L'っ');
            if ((seconds && geminate) || (!seconds && !geminate &&
                (number.text == L"一" || number.text == L"六" || number.text == L"十"))) continue;
            const size_t cut = number.kana.size() + (seconds ? 3 : 2);
            auto prefix = reading.substr(0, cut);
            if (skk.IsUserDictReading(prefix)) return;
            size_t j = 0;
            std::wstring span;
            while (j < parts.size() && span.size() < cut)
            {
                if (skk.IsUserDictReading(parts[j].reading)) return;
                span += parts[j++].reading;
            }
            if (span.size() > cut && times && tail.starts_with(L"かいじっこう"))
            {
                while (j < parts.size() && span.size() < cut + 4)
                {
                    if (skk.IsUserDictReading(parts[j].reading)) return;
                    span += parts[j++].reading;
                }
            }
            if (span != prefix && span != prefix + L"じっこう") return;
            if (skk.IsUserDictReading(span) ||
                (span.size() > cut && skk.IsUserDictReading(L"じっこう"))) return;
            auto count = parts.front().reading == prefix ? std::move(parts.front()) :
                MakeBunsetsuFromReading(prefix, &analyzer, &skk);
            PreferSpelling(count, std::wstring(number.text) + (items ? L"件" : times ? L"回" : L"秒"));
            parts.erase(parts.begin(), parts.begin() + j);
            if (span.size() > cut)
            {
                auto action = MakeBunsetsuFromReading(L"じっこう", &analyzer, &skk);
                PreferSpelling(action, L"実行");
                parts.insert(parts.begin(), std::move(action));
            }
            parts.insert(parts.begin(), std::move(count));
            return;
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
        if (skk && skk->IsLoaded())
        {
            RestoreSplitTerms(morphemes, *skk, analyzer);
            RestoreNounPairs(morphemes, *skk, analyzer);
        }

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
                    IsKanaFormalNoun(morphemes, morphIndex) ||
                    IsKanaModalYou(morphemes, morphIndex) ||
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
                else if (m.restoredSahen && !preserveKana)
                {
                    const auto hit = std::find(b.candidates.begin(), b.candidates.end(), m.lemma);
                    if (hit != b.candidates.end()) std::rotate(b.candidates.begin(), hit, hit + 1);
                }
                else if (!preserveKana && !skkTopIsKatakana)
                {
                    b.candidates = modernranking::PromoteToTop(m.surface, std::move(b.candidates));
                }
            }
            AppendRenyouCandidates(b.reading, analyzer, skk, b.candidates);
            const std::wstring_view next = morphIndex + 1 < morphemes.size()
                ? std::wstring_view(morphemes[morphIndex + 1].surface) : std::wstring_view{};
            const auto preferred = IsKanaDependentVerb(morphemes, morphIndex)
                ? std::wstring_view(m.surface) : ContextualNoun(result, m.surface, next);
            if (!preferred.empty() && (!skk || !skk->IsUserDictReading(m.surface)))
            {
                const auto hit = std::find(b.candidates.begin(), b.candidates.end(), preferred);
                if (hit != b.candidates.end()) std::rotate(b.candidates.begin(), hit, hit + 1);
            }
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
        if (skk && skk->IsLoaded())
        {
            RestoreSahenPrefixes(result, *skk, analyzer);
            RestoreNounEndings(result, *skk, analyzer);
            RestoreParticleBoundaries(result, *skk, analyzer);
            RestoreTechnicalTerms(result, *skk, analyzer);
            RepairTechnicalSplit(result, reading, *skk, analyzer);
            RankConnectedWords(result, reading, *skk, analyzer);
            RankContextPath(result, reading, *skk, analyzer);
            RankDomainWords(result, reading, *skk, analyzer);
            RankEditorialWords(result, reading, *skk, analyzer);
            // The technical lexicon lacks 会議 and can split it back into か + 異議.
            RestoreMeetingBoundary(result, *skk, analyzer);
            RestoreCountedAction(result, reading, *skk, analyzer);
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
            if (reading.ends_with(L"ずみ") && !candidates.empty() && candidates.front().ends_with(L"済") &&
                !skkForDirectCheck->IsUserDictReading(reading))
            {
                const auto full = candidates.front() + L"み";
                const auto found = std::find(candidates.begin(), candidates.end(), full);
                if (found != candidates.end()) std::rotate(candidates.begin(), found, found + 1);
            }
            return candidates;
        }

        const auto& morphemes = parsedReading;
        if (morphemes.empty()) return skkCandidates;

        // Generated paradigms can list 亢進する before 更新する. Prefer the
        // verified noun's inflection only when it already exists in that list.
        const auto& stem = morphemes.front();
        if (morphemes.size() > 1 && stem.restoredSahen && morphemes[1].lemma == L"為る" &&
            reading.starts_with(stem.surface))
        {
            const auto form = stem.lemma + reading.substr(stem.surface.size());
            const auto hit = std::find(skkCandidates.begin(), skkCandidates.end(), form);
            if (hit != skkCandidates.end())
            {
                auto ordered = skkCandidates;
                const auto preferred = ordered.begin() + (hit - skkCandidates.begin());
                std::rotate(ordered.begin(), preferred, preferred + 1);
                return ordered;
            }
        }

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
                const auto index = static_cast<size_t>(&m - morphemes.data());
                const bool trialMiru = IsKanaAuxiliaryVerb(morphemes, index) || IsKanaDependentVerb(morphemes, index);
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
                    IsKanaFormalNoun(morphemes, idx) || IsKanaModalYou(morphemes, idx);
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
                                 IsKanaAuxiliaryVerb(morphemes, static_cast<size_t>(&m - morphemes.data())) ||
                                 IsKanaDependentVerb(morphemes, static_cast<size_t>(&m - morphemes.data())))
                                    ? m.surface
                                    : KanjifyByReading(m.surface, m.lemma, m.lemmaReading);
                else
                    combined += (IsKanaFunctionWord(m) || IsKanaFormalNoun(morphemes, static_cast<size_t>(&m - morphemes.data())) ||
                                 IsKanaModalYou(morphemes, static_cast<size_t>(&m - morphemes.data())) ||
                                 m.lemma.empty() || LemmaIsStretchedFiller(m.lemma, m.surface) ||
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

            if (contentEnd < end)
                for (size_t i = start; i < contentEnd; ++i)
                    merged.contentLength += parts[i].reading.size();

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
