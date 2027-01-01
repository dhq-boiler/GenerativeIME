#include "conversionevents.h"
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <sstream>
#include <locale>
#include <iomanip>

namespace conversionevents
{
std::string Quote(const std::wstring& value)
{
    std::wstring bounded = value.substr(0, 4096);
    if (!bounded.empty() && bounded.back() >= 0xD800 && bounded.back() <= 0xDBFF) bounded.pop_back();
    int n = WideCharToMultiByte(CP_UTF8, 0, bounded.data(), static_cast<int>(bounded.size()), nullptr, 0, nullptr, nullptr);
    std::string utf8(n, '\0');
    if (n) WideCharToMultiByte(CP_UTF8, 0, bounded.data(), static_cast<int>(bounded.size()), utf8.data(), n, nullptr, nullptr);
    std::string out = "\"";
    const char* hex = "0123456789abcdef";
    for (unsigned char c : utf8)
    {
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if (c < 32) { out += "\\u00"; out += hex[c >> 4]; out += hex[c & 15]; }
        else out += c;
    }
    return out + '"';
}

bool Append(const std::string& json, const std::wstring& overridePath)
{
    std::wstring path = overridePath;
    if (path.empty())
    {
#ifdef GENERATIVEIME_TEST_STORE
        // Corpus runs would rotate the user's real correction history in minutes.
        wchar_t file[MAX_PATH];
        const auto n = GetEnvironmentVariableW(L"GIME_TEST_EVENTS", file, MAX_PATH);
        if (!n || n >= MAX_PATH) return false;
        path.assign(file, n);
#else
        PWSTR roaming = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) return false;
        std::wstring dir = std::wstring(roaming) + L"\\GenerativeIME";
        CoTaskMemFree(roaming);
        CreateDirectoryW(dir.c_str(), nullptr);
        path = dir + L"\\conversion-events.jsonl";
#endif
    }
    // Serialize writes AND rotation between IME instances in this desktop session.
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\GenerativeIME.ConversionEvents.v1");
    if (!mutex) return false;
    DWORD wait = WaitForSingleObject(mutex, 20);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) { CloseHandle(mutex); return false; }
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) &&
        (info.nFileSizeHigh || info.nFileSizeLow >= 8 * 1024 * 1024))
    {
        if (!MoveFileExW(path.c_str(), (path + L".1").c_str(), MOVEFILE_REPLACE_EXISTING))
        { ReleaseMutex(mutex); CloseHandle(mutex); return false; }
    }
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool ok = false;
    if (file != INVALID_HANDLE_VALUE)
    {
        const std::string line = json + '\n';
        DWORD written = 0;
        ok = WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written, nullptr) && written == line.size();
        CloseHandle(file);
    }
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    if (!ok) OutputDebugStringW(L"[GenerativeIME] conversion event write failed\n");
    return ok;
}

std::string Session::Base(const std::wstring& type) const
{
    SYSTEMTIME t; GetSystemTime(&t);
    wchar_t timestamp[40];
    swprintf_s(timestamp, L"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ", t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,t.wMilliseconds);
    return "{\"schema\":1,\"timestamp\":" + Quote(timestamp) + ",\"pid\":" + std::to_string(GetCurrentProcessId()) +
        ",\"conversion_id\":" + Quote(id_) + ",\"event\":" + Quote(type) + ",\"reading\":" + Quote(reading_);
}
void Session::Emit(const std::wstring& type, const std::string& fields)
{
    if (Active()) Append(Base(type) + fields + "}", path_);
}
void Session::Begin(const std::wstring& reading, const std::wstring& prev, const std::wstring& next)
{
    if (Active()) Abandon(L"superseded");
    GUID id; wchar_t buffer[40];
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, buffer, 40)) return;
    id_ = buffer; reading_ = reading; initial_.clear(); latest_.clear(); origin_.clear(); edited_ = false;
    Emit(L"begin", ",\"prev_context\":" + Quote(prev) + ",\"next_context\":" + Quote(next) +
         ",\"previous_cancelled_id\":" + Quote(previousCancelled_) + ",\"correction_relation\":\"unknown\"");
    previousCancelled_.clear();
}
void Session::Snapshot(const std::wstring& type, const std::wstring& method, const std::vector<Clause>& clauses)
{
    if (!Active()) return;
    const auto generator = origin_.empty() ? method : origin_;
    std::string fields = ",\"method\":" + Quote(method) + ",\"generation_pipeline\":" + Quote(generator) +
        ",\"candidate_source_detail\":\"pipeline_only\",\"clauses\":[";
    std::wstring text;
    for (size_t i = 0; i < clauses.size(); ++i)
    {
        const auto& c = clauses[i];
        if (c.selected < c.candidates.size()) text += c.candidates[c.selected];
        if (i >= 64) continue;
        if (i) fields += ',';
        fields += "{\"reading\":" + Quote(c.reading) + ",\"selected_index\":" + std::to_string(c.selected) +
            ",\"selected_text\":" + Quote(c.selected < c.candidates.size() ? c.candidates[c.selected] : L"") +
            ",\"candidate_count\":" + std::to_string(c.candidates.size()) + ",\"candidates\":[";
        for (size_t j = 0; j < c.candidates.size() && j < 64; ++j)
        { if (j) fields += ','; fields += Quote(c.candidates[j].substr(0, 256)); }
        fields += "]}";
    }
    if (initial_.empty() || type == L"proposal" || type == L"reranked_proposal") latest_ = text;
    if (initial_.empty()) { initial_ = text; origin_ = method; }
    fields += "],\"clause_count\":" + std::to_string(clauses.size()) + ",\"displayed\":" + Quote(text);
    Emit(type, fields);
}
void Session::Action(const std::wstring& action)
{
    if (action == L"candidate_select" || action == L"boundary_change" || action == L"form_change" || action == L"candidate_reject") edited_ = true;
    Emit(L"action", ",\"action\":" + Quote(action));
}
void Session::Scores(const std::wstring& reading, const std::vector<std::wstring>& candidates,
    const std::vector<double>& scores, const std::wstring& learned, const std::wstring& prev,
    const std::wstring& next, const std::wstring& disposition,
    const std::vector<double>& spanScores, const std::vector<size_t>& tokenCounts)
{
    std::ostringstream values; values.imbue(std::locale::classic()); values << std::setprecision(17);
    values << ",\"clause_reading\":" << Quote(reading) << ",\"ranker\":\"deberta_masked_pll\",\"disposition\":" << Quote(disposition)
        << ",\"prev_context\":" << Quote(prev) << ",\"next_context\":" << Quote(next)
        << ",\"learned_candidate\":" << Quote(learned) << ",\"legacy_bonus\":0.25,\"candidate_count\":" << candidates.size() << ",\"scores\":[";
    for (size_t i = 0; i < candidates.size() && i < 64; ++i)
    {
        if (i) values << ',';
        values << "{\"candidate\":" << Quote(candidates[i]) << ",\"raw_score\":";
        if (i < scores.size() && std::isfinite(scores[i])) values << scores[i]; else values << "null";
        values << ",\"masked_span_score\":";
        if (i < spanScores.size() && std::isfinite(spanScores[i])) values << spanScores[i]; else values << "null";
        values << ",\"token_count\":";
        if (i < tokenCounts.size()) values << tokenCounts[i]; else values << "null";
        values << '}';
    }
    values << ']'; Emit(L"ranking", values.str());
}
std::string Session::Finish(const std::wstring& kind, const std::wstring& finalText)
{
    if (!Active()) return {};
    const auto fields = ",\"initial_proposal\":" + Quote(initial_) + ",\"last_proposal\":" + Quote(latest_) +
        ",\"proposal_method\":" + Quote(origin_) + ",\"final_text\":" + (kind == L"commit" ? Quote(finalText) : "null") +
        ",\"explicit_edit\":" + (edited_ ? "true" : "false") +
        ",\"learning_evidence\":" + Quote(kind != L"commit" ? L"unknown" : edited_ ? L"explicit_edit" : L"passive_acceptance");
    Emit(kind + L"_requested", fields);
    const auto result = Base(kind) + fields;
    if (kind == L"cancel") previousCancelled_ = id_;
    id_.clear();
    return result;
}
void Session::Complete(const std::string& finish, HRESULT result, const std::wstring& path)
{
    if (!finish.empty()) Append(finish + ",\"edit_hresult\":" + std::to_string(static_cast<long>(result)) +
        ",\"edit_session_succeeded\":" + (SUCCEEDED(result) ? "true" : "false") + "}", path);
}
void Session::Abandon(const std::wstring& reason)
{
    Emit(L"abandoned", ",\"reason\":" + Quote(reason) + ",\"final_text\":null,\"learning_evidence\":\"unknown\"");
    if (Active()) previousCancelled_ = id_;
    id_.clear();
}
}
