#include <windows.h>
#include <cstdio>
#include <chrono>
#include "../src/GenerativeIME.Tsf/debertaranker.h"
#include "../src/GenerativeIME.Tsf/contextranking.h"
#include "../src/GenerativeIME.Tsf/contextscoring.h"
#include "../src/GenerativeIME.Tsf/continuationranking.h"
#include "../src/GenerativeIME.Tsf/dictionarycontext.h"
HINSTANCE g_hInst = nullptr;
int main()
{
    auto* ranker = DebertaRanker::GetGlobal();
    if (!ranker || !ranker->IsReady()) { std::puts("FAIL: model not ready"); return 1; }
    struct Case { const wchar_t* prev; const wchar_t* next; std::vector<std::wstring> candidates; const wchar_t* expected; };
    const std::vector<Case> cases = {
        {L"会議で配る", L"を印刷する。", {L"死霊", L"資料"}, L"資料"},
        {L"墓地に潜む", L"が人を襲った。", {L"資料", L"死霊"}, L"死霊"},
        {L"ホーム", L"に設定ファイルを置く。", {L"肺か", L"配下"}, L"配下"},
        {L"別の環境にコードを", L"する。", {L"いしょく", L"移植"}, L"移植"},
        {L"", L"の資料を確認する", {L"会議", L"懐疑", L"海技", L"回議", L"解義", L"かいぎ"}, L"会議"},
        {L"会議で配る資料を印刷する\r墓地に潜む死霊が人を襲う\r会議の", L"を確認する", {L"資料", L"死霊"}, L"資料"},
        {L"日本", L"物件監視協会", {L"自己", L"事故", L"仕込", L"じこ"}, L"事故"},
        {L"", L"紹介をする", {L"自己", L"事故", L"仕込", L"じこ"}, L"自己"},
        {L"半角全角", L"を押す", {L"キー", L"χ", L"Χ", L"🔐", L"🔑", L"🗝️"}, L"キー"},
        {L"", L"", {L"キー", L"χ", L"Χ", L"🔐", L"🔑", L"🗝️"}, L"キー"},
        // The added verb must be selectable without breaking the place name.
        {L"モンハンの大剣にちょっと", L"から別の武器を使う。", {L"秋田", L"飽きた", L"飽田", L"飽き足"}, L"飽きた"},
        {L"旅行で", L"から東京へ帰る。", {L"秋田", L"飽きた", L"飽田", L"飽き足"}, L"秋田"},
        {L"あと一画面に", L"\n", {L"要素", L"沃素", L"ヨウ素", L"I", L"Iodine"}, L"要素"},
        {L"証拠", L"たいおうへ\n", {L"次の", L"つぎの"}, L"次の"},
        {L"", L"端末\n", {L"この", L"此の", L"斯の", L"此", L"好"}, L"この"}
    };
    const wchar_t* readings[] = {L"しりょう", L"しりょう", L"はいか", L"いしょく", L"かいぎ", L"しりょう", L"じこ", L"じこ", L"きー", L"きー", L"あきた", L"あきた", L"ようそ", L"つぎの", L"この"};
    int failures = 0;
    static_assert(std::size(readings) == 15);
    if (cases.size() != std::size(readings)) return 1;
    MecabAnalyzer::GetGlobal();
    for (bool raw : {false, true})
    for (bool withLearning : {false, true})
    {
        std::printf("profile source=%s\n", raw ? "skk" : "fixture+skk");
        size_t hits[2][3]{}, scoredCases = 0, gained = 0, lost = 0;
        std::vector<double> elapsed[2];
        for (size_t i = 0; i < cases.size(); ++i)
        {
            const auto& c = cases[i];
            auto words = raw ? std::vector<std::wstring>{} : c.candidates;
            for (const auto& word : SkkDictionary::GetGlobal()->Lookup(readings[i]))
                if (words.size() < 16 && std::find(words.begin(), words.end(), word) == words.end())
                    words.push_back(word);
            const auto ctx = contextranking::SentenceContext(c.prev, c.next);
            dictionarycontext::PreferredCandidate(ctx.first, readings[i], words,
                MecabAnalyzer::GetGlobal(), SkkDictionary::GetGlobal());
            size_t ranks[2]{};
            for (int mode = 0; mode <= 1; ++mode)
            {
                const auto start = std::chrono::steady_clock::now();
                const auto compound = dictionarycontext::PreferredCandidate(ctx.first, readings[i], words,
                    MecabAnalyzer::GetGlobal(), SkkDictionary::GetGlobal());
                bool scored = false;
                auto ranked = compound.empty() && contextscoring::Eligible(readings[i], words, ctx.first, ctx.second)
                    ? contextscoring::Rank(mode ? ranker : nullptr, words, withLearning && !words.empty() ? words.front() : L"",
                        ctx.first, ctx.second, scored)
                    : contextranking::PreferKatakana(dictionarycontext::Promote(words, compound));
                elapsed[mode].push_back(std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - start).count());
                scoredCases += scored;
                if (!std::is_permutation(words.begin(), words.end(), ranked.begin(), ranked.end())) ++failures;
                const auto found = std::find(ranked.begin(), ranked.end(), c.expected);
                const auto rank = found == ranked.end() ? size_t{999} : size_t(found - ranked.begin() + 1);
                ranks[mode] = rank;
                hits[mode][0] += rank == 1;
                hits[mode][1] += rank <= 3;
                hits[mode][2] += rank <= 10;
            }
            gained += ranks[0] != 1 && ranks[1] == 1;
            lost += ranks[0] == 1 && ranks[1] != 1;
            std::printf("profile case=%zu learned=%d size=%zu rank=%zu->%zu\n", i, withLearning, words.size(), ranks[0], ranks[1]);
        }
        for (int mode = 0; mode <= 1; ++mode)
        {
            auto& times = elapsed[mode];
            std::sort(times.begin(), times.end());
            std::printf("profile learned=%d model=%d n=%zu top1=%zu top3=%zu top10=%zu p95=%.3fms\n",
                withLearning, mode, cases.size(), hits[mode][0], hits[mode][1], hits[mode][2],
                times[(times.size() * 95 + 99) / 100 - 1]);
        }
        std::printf("profile scored=%zu gained=%zu lost=%zu\n", scoredCases, gained, lost);
        if (!scoredCases) ++failures;
        if (!raw && (!gained || lost)) ++failures;
    }
    size_t continuationTests = 0;
    auto* continuation = ContinuationRanker::GetGlobal();
    const std::vector<Case> continuationCases = {
        {L"設計と実装を", L"", {L"勧めよう", L"進めよう", L"薦めよう", L"すすめよう"}, L"進めよう"},
        {L"設計と実装を", L"", {L"進めよう", L"勧めよう", L"薦めよう", L"すすめよう"}, L"進めよう"},
        {L"友人にこの本を", L"", {L"勧めよう", L"進めよう", L"薦めよう", L"すすめよう"}, L"勧めよう"},
        {L"友人にこの本を", L"", {L"進めよう", L"勧めよう", L"薦めよう", L"すすめよう"}, L"勧めよう"},
        {L"静的", L"", {L"解析", L"懐石", L"かいせき"}, L"解析"},
        {L"他にも出題", L"", {L"事例", L"辞令", L"じれい"}, L"事例"},
        {L"設定", L"", {L"方法", L"這う這う", L"ほうほう"}, L"方法"},
        {L"会議で配る", L"", {L"死霊", L"資料"}, L"資料"},
        {L"墓地に潜む", L"", {L"資料", L"死霊"}, L"死霊"},
        {L"参加を", L"", {L"勧めよう", L"進めよう", L"薦めよう", L"すすめよう"}, L"勧めよう"},
        {L"", L"", {L"勧めよう", L"進めよう"}, L"勧めよう"}
    };
    for (const auto& c : continuationCases)
    {
        const auto scores = continuation->ScorePrefix(c.prev, c.candidates);
        const auto result = continuationranking::Reorder(c.candidates, scores);
        const bool ok = continuation->IsReady() && result.front() == c.expected && result.size() == c.candidates.size();
        ++continuationTests; failures += !ok;
        std::printf("continuation EQ/ST case %zu: %s\n", continuationTests, ok ? "PASS" : "FAIL");
    }
    const std::vector<std::wstring> policyWords = {L"勧めよう", L"進めよう", L"薦めよう"};
    struct RemainderCase { const wchar_t* prev; const wchar_t* reading; std::vector<std::wstring> words; const wchar_t* expected; };
    const std::vector<RemainderCase> remainderCases = {
        {L"損切りの概念が他にも", L"ないか", {L"内科", L"内化", L"内火", L"ないか"}, L"ないか"},
        {L"風邪の診察は", L"ないか", {L"ないか", L"内科", L"内化", L"内火"}, L"内科"},
        {L"取引所は", L"こいん", {L"雇員", L"コイン", L"coin", L"Coin", L"COIN", L"🪙"}, L"コイン"},
        {L"役所で働く", L"こいん", {L"コイン", L"雇員"}, L"雇員"},
        {L"銀行の", L"こうざ", {L"講座", L"口座", L"高座"}, L"口座"},
        {L"大学の公開", L"こうざ", {L"口座", L"講座", L"高座"}, L"講座"},
        {L"コスプレイベントの", L"らぐこす", {L"ラグ漉す", L"ラグコス", L"らぐこす"}, L"ラグコス"},
        {L"会議で配る", L"しりょう", {L"資料", L"シリョウ"}, L"資料"},
        {L"大学で学ぶ理", L"か", {L"科", L"カ"}, L"科"}
    };
    for (const auto& c : remainderCases)
    {
        const auto scores = continuation->ScorePrefix(c.prev, c.words);
        const auto result = continuationranking::Reorder(c.words, scores, L"", c.reading);
        const bool ok = continuation->IsReady() && scores.size() == c.words.size() &&
            result.front() == c.expected && result.size() == c.words.size();
        ++continuationTests; failures += !ok;
        std::printf("continuation remainder real-model case %zu: %s\n", continuationTests, ok ? "PASS" : "FAIL");
    }
    const bool spelling = continuationranking::IsKanaAlternative(L"コイン", L"こいん") &&
        continuationranking::IsKanaAlternative(L"ないか", L"ないか") &&
        !continuationranking::IsKanaAlternative(L"ほうほう", L"ほうほう") &&
        !continuationranking::IsKanaAlternative(L"カ", L"か") &&
        !continuationranking::IsKanaAlternative(L"カイン", L"こいん") &&
        !continuationranking::IsKanaAlternative(L"coin", L"こいん") &&
        !continuationranking::IsKanaAlternative(L"コイン", L"");
    ++continuationTests; failures += !spelling;
    std::printf("continuation remainder kana eligibility and reading boundaries: %s\n", spelling ? "PASS" : "FAIL");
    const auto head = [&](std::vector<double> scores) { return continuationranking::Reorder(policyWords, scores).front(); };
    const bool policy = head({0, 0.999}) == policyWords[0] && head({0, 1}) == policyWords[1] &&
        head({0, 1.001}) == policyWords[1] && head({0, 0}) == policyWords[0] && head({}) == policyWords[0] &&
        head({0, NAN}) == policyWords[0] && head({0, INFINITY}) == policyWords[0] &&
        continuationranking::Reorder(policyWords, {0, 1}, policyWords[0]).front() == policyWords[0] &&
        continuationranking::Reorder(policyWords, {0, 2}).back() == policyWords.back() &&
        continuationranking::Previous(L"旧い文章").empty() &&
        continuationranking::Previous(L"設計と実装を〔入力位置〕後文") == L"設計と実装を" &&
        continuationranking::Previous(std::wstring(61, L'あ') + L"〔入力位置〕").size() == 60;
    ++continuationTests; failures += !policy;
    std::printf("continuation BV/ER margin, invalid scores, context and tail: %s\n", policy ? "PASS" : "FAIL");
    const auto many = std::vector<std::wstring>(20, L"資料");
    const bool bounds = continuation->ScorePrefix(L"会議で配る", many).size() == 16 &&
        continuation->ScorePrefix(L"会議で配る", {L"資料", std::wstring(300, L'あ')}).empty();
    ++continuationTests; failures += !bounds;
    std::printf("continuation BV bounded inference: %s\n", bounds ? "PASS" : "FAIL");
    for (size_t i = 0; i < cases.size(); ++i)
    {
        const auto& c = cases[i];
        const auto start = std::chrono::steady_clock::now();
        const auto ctx = contextranking::SentenceContext(c.prev, c.next);
        std::vector<double> spanScores;
        std::vector<size_t> tokenCounts;
        const auto scores = ranker->ScoreCandidates(ctx.first, c.candidates, ctx.second, &spanScores, &tokenCounts);
        const auto baseline = contextranking::ReorderConfirmed(c.candidates, scores, c.candidates[0], spanScores, tokenCounts);
        const auto compound = dictionarycontext::PreferredCandidate(ctx.first, readings[i], c.candidates,
            MecabAnalyzer::GetGlobal(), SkkDictionary::GetGlobal());
        const auto ranked = compound.empty() ? baseline : dictionarycontext::Promote(c.candidates, compound);
        const bool ok = scores.size() == c.candidates.size() && ranked[0] == c.expected;
        failures += !ok;
        std::printf("case %zu: %s %.2f ms", i, ok ? "PASS" : "FAIL",
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        for (double s : scores) std::printf(" %.6f", s);
        std::puts("");
    }
    const bool bounded = ranker->ScoreCandidates(L"", std::vector<std::wstring>(129, L"資料"), L"").empty()
        && ranker->ScoreCandidates(L"", {L""}, L"").empty();
    failures += !bounded;
    std::vector<std::wstring> large(151, L"資料");
    large[0] = L"死霊";
    std::vector<double> spans;
    std::vector<size_t> counts;
    const auto prefixScores = ranker->ScoreCandidatePrefix(L"会議で配る", large, L"を印刷する。", &spans, &counts);
    const auto reordered = contextranking::ReorderScoredPrefix(large, prefixScores, L"死霊", spans, counts);
    const bool prefixOk = prefixScores.size() == 32 && spans.size() == 32 && counts.size() == 32
        && reordered.size() == large.size() && reordered.front() == L"資料"
        && std::equal(large.begin() + 32, large.end(), reordered.begin() + 32)
        && ranker->ScoreCandidates(L"会議で配る", large, L"を印刷する。", &spans, &counts).empty();
    failures += !prefixOk;
    std::printf("large candidate prefix: %s (%zu scored / %zu retained)\n", prefixOk ? "PASS" : "FAIL", prefixScores.size(), reordered.size());
    const std::wstring oversized(300, L'あ');
    const auto limited = ranker->ScoreCandidatePrefix(L"", {L"資料", L"死霊", oversized, L"会議"}, L"", &spans, &counts);
    const bool limitsOk = limited.size() == 2 && spans.size() == 2 && counts.size() == 2
        && ranker->ScoreCandidatePrefix(L"", {oversized}, L"", &spans, &counts).empty()
        && spans.empty() && counts.empty()
        && ranker->ScoreCandidatePrefix(L"", {L""}, L"").empty();
    failures += !limitsOk;
    std::printf("prefix sequence/fallback bounds: %s\n", limitsOk ? "PASS" : "FAIL");
    struct LoanwordCase { const wchar_t* kata; const wchar_t* latin; };
    const LoanwordCase loanwords[] = {
        {L"コンピューター", L"Computer"}, {L"ソフトウェア", L"software"},
        {L"インターネット", L"Internet"}, {L"アイスクリーム", L"ice cream"}
    };
    for (const auto& c : loanwords)
    {
        for (const auto& ctx : std::vector<std::pair<std::wstring, std::wstring>>{
            {L"", L""}, {L"新しい", L"を使う。"}, {L"Use a ", L" today."}})
        {
            const std::vector<std::wstring> words = {c.latin, c.kata};
            const auto scores = ranker->ScoreCandidatePrefix(ctx.first, words, ctx.second, &spans, &counts);
            const auto result = contextranking::ReorderScoredPrefix(words, scores, c.latin, spans, counts);
            const bool ok = scores.size() == words.size() && result.front() == c.kata && result.size() == words.size();
            failures += !ok;
            std::printf("loanword spelling preference: %s\n", ok ? "PASS" : "FAIL");
        }
    }
    struct CompoundCase { const wchar_t* prev; const wchar_t* next; const wchar_t* expected; };
    const CompoundCase compounds[] = {
        {L"誤変換リストを参照してさらに変換", L"改善\n", L"精度"},
        {L"日本語の変換", L"を改善したい。", L"精度"},
        {L"測定", L"を高める。", L"精度"},
        {L"社会保障", L"を改革する。", L"制度"},
        {L"登録", L"を見直す。", L"制度"},
    };
    size_t baselinePass = 0, improvedPass = 0;
    const std::vector<std::wstring> words = {L"制度", L"精度", L"西土"};
    for (size_t i = 0; i < std::size(compounds); ++i)
    {
        const auto& c = compounds[i];
        const auto scores = ranker->ScoreCandidates(c.prev, words, c.next, &spans, &counts);
        const auto baseline = contextranking::ReorderConfirmed(words, scores, L"", spans, counts);
        const auto preferred = dictionarycontext::PreferredCandidate(c.prev, L"せいど", words,
            MecabAnalyzer::GetGlobal(), SkkDictionary::GetGlobal());
        const auto result = preferred.empty() ? baseline : dictionarycontext::Promote(words, preferred);
        const bool ok = scores.size() == words.size() && result.front() == c.expected && result.size() == words.size();
        baselinePass += baseline.front() == c.expected;
        improvedPass += result.front() == c.expected;
        failures += !ok;
        std::printf("compound case %zu: %s baseline=%s\n", i, ok ? "PASS" : "FAIL", baseline.front() == c.expected ? "PASS" : "MISS");
    }
    std::printf("compound context top1: %zu/%zu before, %zu/%zu after\n", baselinePass, std::size(compounds), improvedPass, std::size(compounds));
    std::printf("bounded fallback: %s\nTotal: %zu run, %d failed\n", bounded ? "PASS" : "FAIL", cases.size() + 3 + std::size(compounds) + 3 * std::size(loanwords) + continuationTests, failures);
    return failures ? 1 : 0;
}
