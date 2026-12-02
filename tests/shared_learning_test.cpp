#include "../src/GenerativeIME.Tsf/learningstore.h"
#include <windows.h>
#include <fstream>
#include <iostream>
#include <stdexcept>

// EQ: legacy/scoped records and real processes. ST: pick/exclude/forget.
// ER: concurrent append/compact, write failure, transient file access denial.
static void Check(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

static PROCESS_INFORMATION Start(const std::wstring& mode, const std::wstring& dir, int id = 0)
{
    wchar_t exe[MAX_PATH];
    Check(GetModuleFileNameW(nullptr, exe, MAX_PATH) != 0, "module path");
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" " + mode + L" \"" + dir + L"\" " + std::to_wstring(id);
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    Check(CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                         nullptr, nullptr, &si, &pi), "start child");
    return pi;
}
static void Join(PROCESS_INFORMATION pi)
{
    DWORD wait = WaitForSingleObject(pi.hProcess, 30000), code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    Check(wait == WAIT_OBJECT_0 && code == 0, "child failed or timed out");
}

int wmain(int argc, wchar_t** argv)
{
    try {
        if (argc >= 3) {
            LearningStore store(argv[2]);
            AppContext ctx; ctx.procName = L"Other.exe";
            std::wstring mode = argv[1];
            if (mode == L"pick") Check(SUCCEEDED(store.Record(L"shared", L"new", ctx)), "child record");
            else if (mode == L"exclude") {
                Check(SUCCEEDED(store.Blacklist(L"shared", L"new")), "child blacklist");
                Check(SUCCEEDED(store.BlacklistBoundary(L"boundary", {2, 5})), "child boundary");
            }
            else if (mode == L"forget") Check(SUCCEEDED(store.ForgetReading(L"shared")), "child forget");
            else if (mode == L"many") {
                for (int i = 0; i < 60; ++i) {
                    auto reading = L"writer-" + std::wstring(argv[3]) + L"-" + std::to_wstring(i);
                    Check(SUCCEEDED(store.Record(reading, L"value", ctx)), "parallel append");
                    if (i % 10 == 0) Check(SUCCEEDED(store.ForgetReading(L"removed")), "parallel compact");
                }
            }
            return 0;
        }
        wchar_t temp[MAX_PATH]; Check(GetTempPathW(MAX_PATH, temp), "temp path");
        auto dir = std::wstring(temp) + L"GenerativeIME-sharing-" + std::to_wstring(GetCurrentProcessId());
        Check(CreateDirectoryW(dir.c_str(), nullptr), "isolated directory");
        LearningStore reader(dir), writer(dir);
        AppContext old; old.procName = L"Original.exe"; old.titleNorm = L"Doc";
        Check(SUCCEEDED(reader.Load()), "load empty");
        Check(SUCCEEDED(reader.Record(L"shared", L"old", old)), "initial record");
        Check(reader.GetFav(L"shared", old) == L"old", "initial favorite");
        Join(Start(L"pick", dir));
        Check(reader.GetFav(L"shared", old) == L"new", "live process did not refresh");
        Check(reader.Reorder(L"shared", {L"old", L"new", L"third"}) ==
              std::vector<std::wstring>({L"new", L"old", L"third"}), "reorder shared");
        std::cout << "PASS EQ-1 ST-1 live reader receives other process pick\n";
        Join(Start(L"exclude", dir));
        Check(reader.GetFav(L"shared", old).empty(), "cross-process exclusion");
        Check(reader.Reorder(L"shared", {L"old", L"new"}) == std::vector<std::wstring>({L"old"}), "exclude reorder");
        Check(reader.IsBoundaryBlacklisted(L"boundary", {2,5}), "boundary refresh");
        Check(!reader.IsBoundaryBlacklisted(L"boundary", {2}), "other boundary unchanged");
        std::cout << "PASS ST-2 exclusion and boundary exclusion propagate\n";
        Join(Start(L"forget", dir));
        Check(reader.GetFav(L"shared").empty(), "forgotten reading remained cached");
        Check(SUCCEEDED(writer.Record(L"shared", L"corrected")), "re-record");
        Check(reader.GetFav(L"shared", old) == L"corrected", "re-record refresh");
        std::cout << "PASS ST-3 forget and subsequent correction\n";
        {
            std::ofstream out(dir + L"\\learning.txt", std::ios::binary | std::ios::trunc);
            out << "legacy\tfirst\nlegacy\tsecond\tApp.exe\tClass\tTitle\n"
                   "broken row\nlegacy\tlast\tElse.exe\tOther\tOther\n";
        }
        Check(reader.GetFav(L"legacy", old) == L"last", "legacy row order");
        Check(reader.GetFav(L"shared").empty(), "truncated store stale cache");
        std::cout << "PASS EQ-2 legacy format and truncation refresh\n";
        HANDLE original = CreateFileW((dir + L"\\learning.txt").c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        FILETIME modified{};
        Check(original != INVALID_HANDLE_VALUE && GetFileTime(original, nullptr, nullptr, &modified), "replacement timestamp");
        CloseHandle(original);
        {
            std::ofstream out(dir + L"\\replacement.txt", std::ios::binary);
            out << "legacy\tfirst\nlegacy\tsecond\tApp.exe\tClass\tTitle\n"
                   "broken row\nlegacy\tnext\tElse.exe\tOther\tOther\n";
        }
        HANDLE replacement = CreateFileW((dir + L"\\replacement.txt").c_str(), FILE_WRITE_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        Check(replacement != INVALID_HANDLE_VALUE && SetFileTime(replacement, nullptr, nullptr, &modified), "same timestamp fixture");
        CloseHandle(replacement);
        Check(MoveFileExW((dir + L"\\replacement.txt").c_str(), (dir + L"\\learning.txt").c_str(), MOVEFILE_REPLACE_EXISTING), "replace fixture");
        Check(reader.GetFav(L"legacy", old) == L"next", "same-size same-time replacement stayed stale");
        std::cout << "PASS BV-2 same-size same-time replacement detected by file identity\n";
        Check(SUCCEEDED(writer.Record(L"removed", L"remove")), "compact seed");
        std::vector<PROCESS_INFORMATION> children;
        for (int i = 0; i < 4; ++i) children.push_back(Start(L"many", dir, i));
        for (auto pi : children) Join(pi);
        for (int id = 0; id < 4; ++id) for (int i = 0; i < 60; ++i)
            Check(reader.GetFav(L"writer-" + std::to_wstring(id) + L"-" + std::to_wstring(i)) == L"value", "lost concurrent row");
        Check(reader.GetFav(L"removed").empty(), "compact not applied");
        std::cout << "PASS ER-1 four writers 240 rows survive concurrent compaction\n";
        LearningStore failed(dir + L"\\missing");
        Check(FAILED(failed.Record(L"fail", L"value")), "write failure unreported");
        Check(failed.GetFav(L"fail").empty(), "failed write became favorite");
        Check(reader.Record(L"", L"value") == E_INVALIDARG, "empty reading");
        Check(reader.Record(L"reading", L"") == E_INVALIDARG, "empty picked");
        std::cout << "PASS BV-1 ER-2 invalid input and failed persistence\n";
        HANDLE locked = CreateFileW((dir + L"\\learning.txt").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        Check(locked != INVALID_HANDLE_VALUE, "exclusive fixture");
        Check(reader.GetFav(L"legacy") == L"next", "temporary read failure erased cache");
        CloseHandle(locked);
        Check(reader.GetFav(L"legacy") == L"next", "retry after transient failure");
        std::cout << "PASS ER-3 last good cache survives transient access failure\n";
        auto begin = GetTickCount64();
        for (int i = 0; i < 1000; ++i) Check(reader.GetFav(L"legacy") == L"next", "cached lookup");
        std::cout << "Cached 1000 lookups: " << GetTickCount64() - begin << " ms\n";
        for (auto file : {L"learning.txt", L"blacklist.txt", L"boundary_blacklist.txt"})
            DeleteFileW((dir + L"\\" + file).c_str());
        RemoveDirectoryW(dir.c_str());
        std::cout << "Total: 8 run, 0 failed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL " << e.what() << '\n';
        return 1;
    }
}
