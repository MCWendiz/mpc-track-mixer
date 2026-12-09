// MPC Track Mixer - shared state between the filter and the UI, and persistence.
// Copyright (c) 2026 MPC Track Mixer contributors. MIT License.
#pragma once
#include "Common.h"

struct TrackInfo {
    std::wstring key;   // stable id used to remember volume/selection across files ("#2" when untitled)
    std::wstring name;  // what the user sees
};

struct FolderRule {
    std::wstring path;  // as the user added it (no trailing slash)
    int mode = MODE_ALL;
};

// One opened file. Created by the filter, shared with the UI thread.
class Session {
public:
    std::wstring path;
    std::vector<TrackInfo> tracks;     // fixed after Init
    std::atomic<int> mainIdx{0};       // track the splitter currently outputs
    std::atomic<int> mode{MODE_OFF};
    std::atomic<bool> sel[MAX_TRACKS];
    std::atomic<float> vol[MAX_TRACKS];
    std::atomic<unsigned> changes{0};  // bumped on every user change

    Session();

    // Fills tracks from the splitter's stream list and resolves the starting mode
    // (file's own memory -> folder rule -> last used mode).
    void Init(const std::wstring& filePath, IAMStreamSelect* splitter);
    bool RefreshMainTrack();           // re-reads which track the splitter outputs; true if changed

    // user actions; they persist
    void SetMode(int m);
    void ToggleTrack(int i);
    void SetVolume(int i, float v, bool persist);
    void ResetVolume(int i);

    bool Checked(int i) const;         // what the menu / settings show as checked
    float GainFor(int i) const;        // gain to apply to track i right now
    int TrackCount() const { return (int)tracks.size(); }
    bool Mixing() const { return mode.load() != MODE_OFF && tracks.size() >= 2; }

    void SetSplitter(IAMStreamSelect* p);
    void ReleaseSplitter();

private:
    std::mutex m_lock;
    ComPtr<IAMStreamSelect> m_splitter;
    void SaveFileState();
};

std::shared_ptr<Session> GetActiveSession();
void SetActiveSession(const std::shared_ptr<Session>& s);
void ClearActiveSession(const Session* s);

// ---------------------------------------------------------------- settings (HKCU)
namespace Settings {
    int LastMode();
    void SetLastMode(int m);

    std::vector<FolderRule> Folders();
    void SetFolders(const std::vector<FolderRule>& rules);
    bool FolderModeFor(const std::wstring& file, int& mode);

    float Volume(const std::wstring& key);          // 1.0 when unknown
    void SetVolume(const std::wstring& key, float v);
    int Selected(const std::wstring& key);          // 1 / 0, or -1 when unknown
    void SetSelected(const std::wstring& key, bool on);
}

// ---------------------------------------------------------------- per-file memory (NTFS alternate data stream)
namespace FileState {
    bool Read(const std::wstring& file, int& mode, std::vector<std::wstring>& offKeys);
    bool Write(const std::wstring& file, int mode, const std::vector<std::wstring>& offKeys);
}
