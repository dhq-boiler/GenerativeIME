#pragma once

#include <windows.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <utility>

// Commit provenance only. Learning priority is global across all apps.
struct AppContext
{
    std::wstring procName; // basename of executable, e.g. "Code.exe"
    std::wstring windowClass; // GetClassName of the top window
    std::wstring titleNorm; // GetWindowText, trimmed / de-tabbed / truncated

    bool Empty() const
    {
        return procName.empty() && windowClass.empty() && titleNorm.empty();
    }

    // Captures the current foreground window. If hwnd is nullptr uses
    // GetForegroundWindow(). Best-effort — returns a partially-populated
    // AppContext (or all-empty) if a Win32 call fails, never throws.
    static AppContext Capture(HWND hwnd = nullptr);
};

// Shared last-picked candidate store. All apps use the latest record for a
// reading; queries refresh changed files under a cross-process mutex.
class LearningStore
{
public:
    // An explicit directory isolates integration tests from the user profile.
    explicit LearningStore(std::wstring directory = {});

    // Reads the store from disk. Safe to call multiple times; later calls
    // refresh from disk (useful if another process / instance edited it).
    HRESULT Load();

    // Test seam: load from an arbitrary UTF-8 learning.txt path (same
    // format as the production file) instead of %APPDATA%. Used by unit
    // tests to verify legacy-format loading without touching the
    // user's real learning.txt. The blacklist / boundary-blacklist files
    // still point at their production paths; tests that need those
    // together with a custom main file should skip this overload.
    HRESULT LoadFromFile(const std::wstring& mainStorePath);

    // Records (reading -> picked) globally; `ctx` is provenance and appends to disk
    // immediately so a crash before the next entry doesn't lose the
    // choice. Context columns record provenance only.
    HRESULT Record(const std::wstring& reading, const std::wstring& picked,
                   const AppContext& ctx);
    // Legacy overload — same as Record(..., AppContext{}).
    HRESULT Record(const std::wstring& reading, const std::wstring& picked)
    {
        return Record(reading, picked, AppContext{});
    }

    // Reorder `candidates` so the most-recently-picked one for `reading`
    // (if present) is at index 0; blacklisted entries get dropped
    // entirely. If the blacklist would empty the list the original is
    // returned unchanged (better to surface something than nothing).
    std::vector<std::wstring> Reorder(const std::wstring& reading,
                                      const std::vector<std::wstring>& candidates) const;

    // Latest shared pick, independent of ctx. Candidate exclusions win.
    std::wstring GetFav(const std::wstring& reading, const AppContext& ctx) const;
    // Legacy overload — global (empty ctx) lookup.
    std::wstring GetFav(const std::wstring& reading) const
    {
        return GetFav(reading, AppContext{});
    }

    // Opt-out a candidate so future Reorder() drops it from the result.
    // Persisted to a blacklist file alongside learning.txt; survives
    // restart. Idempotent — re-blacklisting the same pair is a no-op.
    HRESULT Blacklist(const std::wstring& reading, const std::wstring& word);

    // Wipe every previously-recorded pick for `reading` from BOTH the
    // in-memory maps and the on-disk learning.txt. Used by the Ctrl+Shift+
    // F5 misconvert log: when the user flags a bad commit we want the
    // wrong pick to stop overriding the dictionary head. Empty `reading`
    // is a no-op. Rewrites learning.txt to drop matching lines (streaming
    // read + atomic replace) — the file is normally small so the compact
    // is cheap; I/O failures preserve the last good cache. Shared queries
    // refresh after successful persistence.
    HRESULT ForgetReading(const std::wstring& reading);

    // Negative bunsetsu-boundary learning. When the user opts out of a
    // bunsetsu partition (Shift+Delete in Phase B), the offending
    // boundary array — END character indices of every bunsetsu except
    // the last — is recorded as forbidden for that composite reading.
    // Next time TryConvertAsync sees SplitMecab produce the same
    // boundaries, it skips Phase B entirely so the SKK / MeCab pipeline
    // gets a chance to try an alternative segmentation.
    HRESULT BlacklistBoundary(const std::wstring& reading,
                              const std::vector<size_t>& endOffsets);
    bool IsBoundaryBlacklisted(const std::wstring& reading,
                               const std::vector<size_t>& endOffsets) const;

private:
    HRESULT LoadMainFileUnlocked(const std::wstring& path) const;
    HRESULT LoadUnlocked() const;
    void RefreshUnlocked() const;
    std::vector<unsigned long long> DiskStamp() const;
    std::wstring m_directory;
    std::wstring m_mainOverride;
    mutable std::vector<unsigned long long> m_diskStamp;
    mutable bool m_loaded = false;
    std::wstring StorePath() const;
    std::wstring BlacklistPath() const;
    std::wstring BoundaryBlacklistPath() const;

    // All valid two/five-field rows use global last-write-wins priority.
    mutable std::unordered_map<std::wstring, std::wstring> m_lastPicked;

    mutable std::unordered_map<std::wstring, std::unordered_set<std::wstring>> m_blacklist;
    // Key: composite reading. Value: set of forbidden end-offset arrays,
    // each serialized as a comma-joined wstring ("4,10") for fast hash
    // lookup without writing a custom hasher for vector<size_t>.
    mutable std::unordered_map<std::wstring, std::unordered_set<std::wstring>> m_boundaryBlacklist;
};
