#include <windows.h>
#include <cstdio>
#include <chrono>
#include "../src/GenerativeIME.Tsf/debertaranker.h"
#include "../src/GenerativeIME.Tsf/contextranking.h"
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
        {L"", L"", {L"キー", L"χ", L"Χ", L"🔐", L"🔑", L"🗝️"}, L"キー"}
    };
    int failures = 0;
    for (size_t i = 0; i < cases.size(); ++i)
    {
        const auto& c = cases[i];
        const auto start = std::chrono::steady_clock::now();
        const auto ctx = contextranking::SentenceContext(c.prev, c.next);
        std::vector<double> spanScores;
        std::vector<size_t> tokenCounts;
        const auto scores = ranker->ScoreCandidates(ctx.first, c.candidates, ctx.second, &spanScores, &tokenCounts);
        const auto ranked = contextranking::ReorderConfirmed(c.candidates, scores, c.candidates[0], spanScores, tokenCounts);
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
    std::printf("bounded fallback: %s\nTotal: 11 run, %d failed\n", bounded ? "PASS" : "FAIL", failures);
    return failures ? 1 : 0;
}
