#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace conversionevents
{
struct Clause
{
    std::wstring reading;
    std::vector<std::wstring> candidates;
    size_t selected = 0;
};

// JSONL diagnostics are independent of learning.txt. Empty override uses AppData.
bool Append(const std::string& json, const std::wstring& path = {});
std::string Quote(const std::wstring& value);

class Session
{
public:
    explicit Session(std::wstring path = {}) : path_(std::move(path)) {}
    void Begin(const std::wstring& reading, const std::wstring& prev,
               const std::wstring& next);
    bool Active() const { return !id_.empty(); }
    void Snapshot(const std::wstring& type, const std::wstring& method,
                  const std::vector<Clause>& clauses);
    void Action(const std::wstring& action);
    void Scores(const std::wstring& reading, const std::vector<std::wstring>& candidates,
                const std::vector<double>& scores, const std::wstring& learned,
                const std::wstring& prev, const std::wstring& next,
                const std::wstring& disposition,
                const std::vector<double>& spanScores = {},
                const std::vector<size_t>& tokenCounts = {});
    // Detach at request time: an asynchronous completion must keep this ID even
    // if the user has already started another conversion.
    std::string Finish(const std::wstring& kind, const std::wstring& finalText);
    void Abandon(const std::wstring& reason);
    static void Complete(const std::string& finish, HRESULT result,
                         const std::wstring& path = {});
private:
    void Emit(const std::wstring& type, const std::string& fields = {});
    std::string Base(const std::wstring& type) const;
    std::wstring path_, id_, reading_, initial_, latest_, origin_;
    std::wstring previousCancelled_;
    bool edited_ = false;
};
}
