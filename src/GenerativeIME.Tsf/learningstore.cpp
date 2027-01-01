#include "learningstore.h"
#include <windows.h>
#include <shlobj.h>
#include <psapi.h>
#include <fstream>
#include <sstream>
#include <cwctype>

#pragma comment(lib, "shell32.lib")

// -- AppContext -----------------------------------------------------------

AppContext AppContext::Capture(HWND hwnd)
{
    AppContext c;
    if (!hwnd) hwnd = GetForegroundWindow();
    if (!hwnd) return c;

    wchar_t cls[256] = {0};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) > 0) c.windowClass = cls;

    wchar_t title[512] = {0};
    if (GetWindowTextW(hwnd, title, ARRAYSIZE(title)) > 0)
    {
        std::wstring t = title;
        // De-tab / de-newline / de-RS so storage stays parseable.
        for (auto& ch : t)
        {
            if (ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == L'\x1E')
                ch = L' ';
        }
        // Trim trailing whitespace.
        while (!t.empty() && iswspace(t.back())) t.pop_back();
        // Trim leading whitespace.
        size_t start = 0;
        while (start < t.size() && iswspace(t[start])) ++start;
        if (start) t.erase(0, start);
        // Truncate: 60 wchar_t is enough to distinguish e.g. Chrome tabs
        // ("ChatGPT — foo bar" vs "GitLab · project · main") without
        // storing per-file title variations (line numbers, dirty flags).
        if (t.size() > 60) t.resize(60);
        c.titleNorm = std::move(t);
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid)
    {
        HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (hProc)
        {
            wchar_t path[MAX_PATH] = {0};
            DWORD sz = MAX_PATH;
            if (QueryFullProcessImageNameW(hProc, 0, path, &sz))
            {
                std::wstring p(path, sz);
                auto slash = p.find_last_of(L"\\/");
                c.procName = (slash != std::wstring::npos) ? p.substr(slash + 1) : p;
            }
            CloseHandle(hProc);
        }
    }
    return c;
}

namespace
{
    // Stable path-derived name, shared by every process using this user store.
    // Readers and writers take the same mutex, including compact/replace.
    class StoreLock
    {
        HANDLE m_handle = nullptr;
        bool m_owned = false;
    public:
        explicit StoreLock(const std::wstring& path, DWORD timeout = 1000)
        {
            unsigned long long hash = 14695981039346656037ULL;
            for (wchar_t c : path) { hash ^= towupper(c); hash *= 1099511628211ULL; }
            auto name = L"Local\\GenerativeIME-Learning-" + std::to_wstring(hash);
            m_handle = CreateMutexW(nullptr, FALSE, name.c_str());
            if (m_handle) {
                DWORD wait = WaitForSingleObject(m_handle, timeout);
                m_owned = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
            }
        }
        ~StoreLock() { if (m_owned) ReleaseMutex(m_handle); if (m_handle) CloseHandle(m_handle); }
        explicit operator bool() const { return m_owned; }
        StoreLock(const StoreLock&) = delete;
        StoreLock& operator=(const StoreLock&) = delete;
    };
}

namespace
{
    std::string ToUtf8(const std::wstring& w)
    {
        if (w.empty()) return {};
        int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        std::string s(n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
        return s;
    }

    std::wstring FromUtf8(const std::string& s)
    {
        if (s.empty()) return {};
        int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        std::wstring w(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
        return w;
    }
}

#ifdef GENERATIVEIME_TEST_STORE
// Test binaries cannot resolve any learning file into the user's profile.
static std::wstring TestStorePath(const wchar_t* name)
{
    static const std::wstring directory = []() -> std::wstring {
        wchar_t temp[MAX_PATH];
        const DWORD size = GetTempPathW(MAX_PATH, temp);
        if (!size || size >= MAX_PATH) return {};
        GUID id;
        wchar_t guid[40];
        if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, guid, 40)) return {};
        std::wstring dir = std::wstring(temp) + L"GenerativeIME-tests-" + guid;
        if (!CreateDirectoryW(dir.c_str(), nullptr)) return {};
        return dir;
    }();
    return directory.empty() ? L"" : directory + L"\\" + name;
}
#endif

LearningStore::LearningStore(std::wstring directory) : m_directory(std::move(directory))
{
    // Resolve the profile once, rather than calling the shell on each query.
    if (m_directory.empty()) {
        auto path = StorePath();
        auto slash = path.find_last_of(L"\\/");
        if (slash != std::wstring::npos) m_directory = path.substr(0, slash);
    }
}

std::wstring LearningStore::StorePath() const
{
    if (!m_mainOverride.empty()) return m_mainOverride;
    if (!m_directory.empty()) return m_directory + L"\\learning.txt";
#ifdef GENERATIVEIME_TEST_STORE
    return TestStorePath(L"learning.txt");
#else
    PWSTR appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)))
        return L"";
    std::wstring dir = appData;
    CoTaskMemFree(appData);
    dir += L"\\GenerativeIME";
    // CreateDirectoryW on an existing path returns FALSE w/ ERROR_ALREADY_EXISTS;
    // we ignore both that and ERROR_PATH_NOT_FOUND for the parent (rare on AppData).
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\learning.txt";
#endif
}

std::wstring LearningStore::BlacklistPath() const
{
    if (!m_directory.empty()) return m_directory + L"\\blacklist.txt";
#ifdef GENERATIVEIME_TEST_STORE
    return TestStorePath(L"blacklist.txt");
#else
    PWSTR appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)))
        return L"";
    std::wstring dir = appData;
    CoTaskMemFree(appData);
    dir += L"\\GenerativeIME";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\blacklist.txt";
#endif
}

std::wstring LearningStore::BoundaryBlacklistPath() const
{
    if (!m_directory.empty()) return m_directory + L"\\boundary_blacklist.txt";
#ifdef GENERATIVEIME_TEST_STORE
    return TestStorePath(L"boundary_blacklist.txt");
#else
    PWSTR appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)))
        return L"";
    std::wstring dir = appData;
    CoTaskMemFree(appData);
    dir += L"\\GenerativeIME";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\boundary_blacklist.txt";
#endif
}

namespace
{
    std::wstring JoinBoundary(const std::vector<size_t>& endOffsets)
    {
        // Empty TSV fields are ignored on reload. A single clause has no internal offsets.
        if (endOffsets.empty()) return L"-";
        std::wstring s;
        for (size_t i = 0; i < endOffsets.size(); ++i)
        {
            if (i) s.push_back(L',');
            s += std::to_wstring(endOffsets[i]);
        }
        return s;
    }
}

HRESULT LearningStore::LoadMainFileUnlocked(const std::wstring& mainStorePath) const
{
    m_lastPicked.clear();

    if (!mainStorePath.empty())
    {
        std::ifstream f(mainStorePath, std::ios::binary);
        if (f.is_open())
        {
            std::string line;
            while (std::getline(f, line))
            {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                // Split by tab. Format is either:
                //   reading\tpicked                            (legacy)
                //   reading\tpicked\tproc\tclass\ttitleNorm    (2026-07-02+)
                // Anything else (0 or 3-4 tabs) is a corrupt row; skip.
                std::vector<std::string> parts;
                {
                    size_t start = 0;
                    while (true)
                    {
                        auto pos = line.find('\t', start);
                        if (pos == std::string::npos)
                        {
                            parts.push_back(line.substr(start));
                            break;
                        }
                        parts.push_back(line.substr(start, pos - start));
                        start = pos + 1;
                    }
                }
                if (parts.size() != 2 && parts.size() != 5) continue;

                std::wstring reading = FromUtf8(parts[0]);
                std::wstring picked = FromUtf8(parts[1]);
                if (reading.empty() || picked.empty()) continue;

                // Both legacy and contextual rows now share one last-write-wins map.
                // Context columns remain readable provenance, never lookup priority.
                m_lastPicked[reading] = picked;
            }
        }
    }
    return S_OK;
}

HRESULT LearningStore::LoadUnlocked() const
{
    // A transient sharing/access failure must not erase the last good cache.
    for (const auto& path : {StorePath(), BlacklistPath(), BoundaryBlacklistPath()})
    {
        HANDLE f = CreateFileW(path.c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE)
        {
            DWORD error = GetLastError();
            if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
                return HRESULT_FROM_WIN32(error);
        }
        else CloseHandle(f);
    }
    // Split for testability: LoadFromFile handles the main store (which
    // tests can point at a temp file) and Load layers on the two blacklist
    // files, whose paths stay fixed to %APPDATA%.
    HRESULT hr = LoadMainFileUnlocked(StorePath());
    if (FAILED(hr)) return hr;

    m_blacklist.clear();
    // Blacklist is loaded independently of the main store; missing /
    // unreadable blacklist file is fine (first run / never opted out).
    std::wstring blPath = BlacklistPath();
    if (!blPath.empty())
    {
        std::ifstream f(blPath, std::ios::binary);
        if (f.is_open())
        {
            std::string line;
            while (std::getline(f, line))
            {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                auto tab = line.find('\t');
                if (tab == std::string::npos) continue;
                std::wstring reading = FromUtf8(line.substr(0, tab));
                std::wstring word = FromUtf8(line.substr(tab + 1));
                if (!reading.empty() && !word.empty())
                {
                    m_blacklist[reading].insert(word);
                }
            }
        }
    }

    // Boundary blacklist: same format (reading\tjoined), but the second
    // column is a comma-joined list of end-offset integers.
    m_boundaryBlacklist.clear();
    std::wstring bbPath = BoundaryBlacklistPath();
    if (!bbPath.empty())
    {
        std::ifstream f(bbPath, std::ios::binary);
        if (f.is_open())
        {
            std::string line;
            while (std::getline(f, line))
            {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                auto tab = line.find('\t');
                if (tab == std::string::npos) continue;
                std::wstring reading = FromUtf8(line.substr(0, tab));
                std::wstring joined = FromUtf8(line.substr(tab + 1));
                if (!reading.empty() && !joined.empty())
                {
                    m_boundaryBlacklist[reading].insert(joined);
                }
            }
        }
    }
    return S_OK;
}

HRESULT LearningStore::Record(const std::wstring& reading, const std::wstring& picked,
                              const AppContext& ctx)
{
    if (reading.empty() || picked.empty()) return E_INVALIDARG;
    StoreLock lock(StorePath());
    if (!lock) return E_FAIL;
    std::ofstream f(StorePath(), std::ios::binary | std::ios::app);
    if (!f.is_open()) return E_FAIL;
    // Retain the five-column format for compatibility and provenance.
    f << ToUtf8(reading) << '\t' << ToUtf8(picked) << '\t'
      << ToUtf8(ctx.procName) << '\t' << ToUtf8(ctx.windowClass) << '\t'
      << ToUtf8(ctx.titleNorm) << '\n';
    f.flush();
    if (!f) return E_FAIL;
    f.close();
    m_loaded = false;
    RefreshUnlocked();
    return S_OK;
}

HRESULT LearningStore::Blacklist(const std::wstring& reading, const std::wstring& word)
{
    if (reading.empty() || word.empty()) return E_INVALIDARG;
    StoreLock lock(StorePath());
    if (!lock) return E_FAIL;
    RefreshUnlocked();
    if (m_blacklist[reading].contains(word)) return S_OK;
    std::ofstream f(BlacklistPath(), std::ios::binary | std::ios::app);
    if (!f.is_open()) return E_FAIL;
    f << ToUtf8(reading) << '\t' << ToUtf8(word) << '\n';
    f.flush();
    if (!f) return E_FAIL;
    f.close();
    m_loaded = false;
    RefreshUnlocked();
    return S_OK;
}

HRESULT LearningStore::ForgetReading(const std::wstring& reading)
{
    if (reading.empty()) return E_INVALIDARG;

    StoreLock lock(StorePath());
    if (!lock) return E_FAIL;
    RefreshUnlocked();

    // Disk compact: rewrite learning.txt without any row for this reading.
    // Streaming read into memory, filter, atomic replace. The file is
    // typically small (a few thousand lines at most before the user gets
    // around to a full cleanup), so the O(N) rewrite is cheap and the
    // append-only fast path stays unchanged for the common commit case.
    std::wstring path = StorePath();
    if (path.empty()) return E_FAIL;

    std::ifstream in(path, std::ios::binary);
    if (!in.is_open())
    {
        return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES ? S_OK : E_FAIL;
    }

    std::vector<std::string> keep;
    keep.reserve(1024);
    std::string readingUtf8 = ToUtf8(reading);
    std::string line;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // Row starts with reading + '\t'. Any row whose first tab-separated
        // field EQUALS our reading is dropped; everything else survives.
        auto tab = line.find('\t');
        if (tab != std::string::npos && line.compare(0, tab, readingUtf8) == 0)
            continue;
        keep.push_back(std::move(line));
    }
    in.close();

    // Atomic replace via a tmp file next door so a crash mid-write leaves
    // the old learning.txt intact rather than a half-truncated one.
    std::wstring tmp = path + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return E_FAIL;
        for (const auto& row : keep) out << row << '\n';
        out.flush();
        if (!out) return E_FAIL;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
    {
        DWORD error = GetLastError();
        DeleteFileW(tmp.c_str());
        return HRESULT_FROM_WIN32(error);
    }
    m_loaded = false;
    RefreshUnlocked();
    return S_OK;
}

HRESULT LearningStore::BlacklistBoundary(const std::wstring& reading,
                                         const std::vector<size_t>& endOffsets)
{
    if (reading.empty()) return E_INVALIDARG;
    StoreLock lock(StorePath());
    if (!lock) return E_FAIL;
    RefreshUnlocked();
    std::wstring joined = JoinBoundary(endOffsets);
    if (m_boundaryBlacklist[reading].contains(joined)) return S_OK;
    std::ofstream f(BoundaryBlacklistPath(), std::ios::binary | std::ios::app);
    if (!f.is_open()) return E_FAIL;
    f << ToUtf8(reading) << '\t' << ToUtf8(joined) << '\n';
    f.flush();
    if (!f) return E_FAIL;
    f.close();
    m_loaded = false;
    RefreshUnlocked();
    return S_OK;
}

bool LearningStore::IsBoundaryBlacklisted(const std::wstring& reading,
                                          const std::vector<size_t>& endOffsets) const
{
    StoreLock lock(StorePath(), 0);
    if (lock) RefreshUnlocked();
    auto it = m_boundaryBlacklist.find(reading);
    if (it == m_boundaryBlacklist.end()) return false;
    return it->second.contains(JoinBoundary(endOffsets));
}

std::unordered_set<std::wstring> LearningStore::ExcludedCandidates(const std::wstring& reading) const
{
    StoreLock lock(StorePath(), 0);
    if (lock) RefreshUnlocked();
    const auto it = m_blacklist.find(reading);
    if (it == m_blacklist.end()) return {};
    return it->second;
}

bool LearningStore::IsBlacklisted(const std::wstring& reading, const std::wstring& word) const
{
    StoreLock lock(StorePath(), 0);
    if (lock) RefreshUnlocked();
    const auto it = m_blacklist.find(reading);
    return it != m_blacklist.end() && it->second.contains(word);
}

std::wstring LearningStore::GetFav(const std::wstring& reading, const AppContext& ctx) const
{
    (void)ctx; // All learning is shared across apps, windows, and processes.
    StoreLock lock(StorePath(), 0);
    if (lock) RefreshUnlocked();
    auto it = m_lastPicked.find(reading);
    if (it == m_lastPicked.end()) return {};
    auto bl = m_blacklist.find(reading);
    if (bl != m_blacklist.end() && bl->second.contains(it->second)) return {};
    return it->second;
}

std::vector<std::wstring> LearningStore::Reorder(
    const std::wstring& reading,
    const std::vector<std::wstring>& candidates, bool fallbackToReading) const
{
    if (candidates.empty()) return candidates;
    StoreLock lock(StorePath(), 0);
    if (lock) RefreshUnlocked();

    std::vector<std::wstring> filtered;
    auto blIt = m_blacklist.find(reading);
    if (blIt == m_blacklist.end())
    {
        filtered = candidates;
    }
    else
    {
        filtered.reserve(candidates.size());
        for (const auto& c : candidates)
        {
            if (!blIt->second.contains(c)) filtered.push_back(c);
        }
        if (filtered.empty())
            return fallbackToReading ? std::vector<std::wstring>{reading} : candidates;
    }

    auto it = m_lastPicked.find(reading);
    if (it == m_lastPicked.end()) return filtered;

    const std::wstring& fav = it->second;
    std::vector<std::wstring> out;
    out.reserve(filtered.size() + 1);

    bool found = false;
    for (const auto& c : filtered)
    {
        if (!found && c == fav)
        {
            found = true;
            continue;
        }
        out.push_back(c);
    }
    if (!found)
    {
        // Favorite isn't in the (post-blacklist) candidate set — either a
        // newer analyzer produced a different top candidate, or the user
        // blacklisted the previous favorite. Returning a "ghost" fav
        // would force a stale pick back to the top forever; better to
        // let the live candidates speak for themselves.
        return filtered;
    }
    out.insert(out.begin(), fav);
    return out;
}

std::vector<unsigned long long> LearningStore::DiskStamp() const
{
    std::vector<unsigned long long> stamp;
    for (const auto& path : {StorePath(), BlacklistPath(), BoundaryBlacklistPath()}) {
        HANDLE file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        BY_HANDLE_FILE_INFORMATION info{};
        bool ok = file != INVALID_HANDLE_VALUE && GetFileInformationByHandle(file, &info);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        stamp.push_back(ok);
        stamp.push_back((static_cast<unsigned long long>(info.ftLastWriteTime.dwHighDateTime) << 32) | info.ftLastWriteTime.dwLowDateTime);
        stamp.push_back((static_cast<unsigned long long>(info.nFileSizeHigh) << 32) | info.nFileSizeLow);
        stamp.push_back((static_cast<unsigned long long>(info.nFileIndexHigh) << 32) | info.nFileIndexLow);
    }
    return stamp;
}

void LearningStore::RefreshUnlocked() const
{
    auto stamp = DiskStamp();
    if (m_loaded && stamp == m_diskStamp) return;
    if (SUCCEEDED(LoadUnlocked())) {
        m_diskStamp = std::move(stamp);
        m_loaded = true;
    }
}

HRESULT LearningStore::Load()
{
    StoreLock lock(StorePath());
    if (!lock) return E_FAIL;
    HRESULT hr = LoadUnlocked();
    if (SUCCEEDED(hr)) { m_diskStamp = DiskStamp(); m_loaded = true; }
    return hr;
}

HRESULT LearningStore::LoadFromFile(const std::wstring& mainStorePath)
{
    m_mainOverride = mainStorePath;
    return Load();
}
