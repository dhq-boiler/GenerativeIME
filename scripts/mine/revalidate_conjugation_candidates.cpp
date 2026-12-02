// Read-only batch probe of archived review candidates against current IME code.
// No old ADD verdict is trusted: validate the reading and report missing forms.
#include <windows.h>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include "bunsetsu.h"
#include "mecabanalyzer.h"
#include "modernranking.h"
#include "skkdictionary.h"

HINSTANCE g_hInst = nullptr;

static std::wstring Wide(const std::string& s)
{
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
static std::string Utf8(const std::wstring& w)
{
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    if (n) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
static std::vector<std::string> Fields(const std::string& s, char separator)
{
    std::vector<std::string> result;
    std::istringstream in(s);
    std::string value;
    while (std::getline(in, value, separator)) result.push_back(value);
    return result;
}
static std::string Joined(const std::vector<std::wstring>& words)
{
    std::string out;
    for (const auto& w : words) { if (!out.empty()) out += '/'; out += Utf8(w); }
    return out;
}

int main(int argc, char** argv)
{
    if (argc != 3) { std::cerr << "usage: revalidate_conjugation_candidates review.tsv output.tsv\n"; return 2; }
    auto* skk = SkkDictionary::GetGlobal();
    auto* mecab = MecabAnalyzer::GetGlobal();
    if (!skk || !skk->IsLoaded() || !mecab || !mecab->IsReady()) { std::cerr << "dictionary/analyzer unavailable\n"; return 1; }
    std::ifstream input(Wide(argv[1]), std::ios::binary);
    std::ofstream output(Wide(argv[2]), std::ios::binary);
    if (!input || !output) { std::cerr << "input/output unavailable\n"; return 1; }
    output << "reading\tdirect\tuser\thead\traw\tcandidates\texpected\tmissing_valid\trejected\tsplit_top\n";
    std::string line;
    size_t rows = 0, missing = 0, rejected = 0;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto fields = Fields(line, '\t');
        if (fields.size() != 4 || fields[0] != "REVIEW") { std::cerr << "malformed review row\n"; return 1; }
        const auto reading = Wide(fields[1]);
        const auto raw = skk->Lookup(reading);
        auto candidates = raw;
        const bool direct = skk->HasDirectEntry(reading);
        if (!direct) candidates.erase(std::remove_if(candidates.begin(), candidates.end(), [&](const auto& c) {
            return !bunsetsu::ReadsAs(c, reading, *mecab);
        }), candidates.end());
        candidates = modernranking::PromoteToTop(reading, std::move(candidates));
        if (!candidates.empty() && !skk->IsUserDictReading(reading))
            candidates = bunsetsu::MergeMecabVerbForms(reading, *mecab, candidates, skk);
        const auto splitTop = bunsetsu::JoinSelected(bunsetsu::SplitMecab(reading, *mecab, skk));
        const auto head = candidates.empty() ? splitTop : candidates.front();
        std::vector<std::wstring> absent, invalid, expected;
        for (const auto& word : Fields(fields[3], '/')) {
            if (word.empty()) continue;
            const auto surface = Wide(word);
            expected.push_back(surface);
            if (!bunsetsu::ReadsAs(surface, reading, *mecab)) invalid.push_back(surface);
            else if (std::find(candidates.begin(), candidates.end(), surface) == candidates.end()) absent.push_back(surface);
        }
        ++rows; missing += absent.size(); rejected += invalid.size();
        output << fields[1] << '\t' << direct << '\t' << skk->IsUserDictReading(reading) << '\t' << Utf8(head)
               << '\t' << Joined(raw) << '\t' << Joined(candidates) << '\t' << Joined(expected)
               << '\t' << Joined(absent) << '\t' << Joined(invalid) << '\t' << Utf8(splitTop) << '\n';
        if (rows % 500 == 0) std::cout << "probed " << rows << '\n';
    }
    if (!input.eof() || !output) { std::cerr << "I/O failure\n"; return 1; }
    std::cout << "rows=" << rows << " missing_valid=" << missing << " rejected_readings=" << rejected << '\n';
    return 0;
}
