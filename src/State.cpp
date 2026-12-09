// MPC Track Mixer - shared state between the filter and the UI, and persistence.
// Copyright (c) 2026 MPC Track Mixer contributors. MIT License.
#include "State.h"
#include <algorithm>
#include <cmath>
#include <cwctype>

// ================================================================ strings
static const Strings kRu = {
    L"Настройки…",
    { L"Выкл", L"Смешивать все", L"Смешивать выбранные" },
    L"Дорожка %d",
    L"Track Mixer — настройки",
    L"Сейчас ничего не открыто",
    L"В этом файле одна звуковая дорожка",
    L"Режим",
    L"Дорожки",
    L"Папки",
    L"+ Добавить папку",
    L"Можно перетащить папку сюда из проводника",
    L"Если файла и его папки нет в списке, включается последний выбранный режим.",
    L"Папок пока нет",
    L"Режим для папки",
    L"Убрать",
    L"Колёсико — шаг 5 %, двойной клик — 100 %",
};
static const Strings kEn = {
    L"Settings…",
    { L"Off", L"Mix all", L"Mix selected" },
    L"Track %d",
    L"Track Mixer — settings",
    L"Nothing is playing",
    L"This file has one audio track",
    L"Mode",
    L"Tracks",
    L"Folders",
    L"+ Add folder",
    L"You can drop a folder here from Explorer",
    L"Files outside the listed folders use the last selected mode.",
    L"No folders yet",
    L"Mode for folder",
    L"Remove",
    L"Wheel: 5 % steps, double-click: 100 %",
};

const Strings& S()
{
    static const Strings* s = (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN) ? &kRu : &kEn;
    return *s;
}

// ================================================================ path helpers
std::wstring NormalizeDir(const std::wstring& path)
{
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetFullPathNameW(path.c_str(), (DWORD)std::size(buf), buf, nullptr);
    std::wstring r = (n > 0 && n < std::size(buf)) ? std::wstring(buf, n) : path;
    for (auto& c : r) if (c == L'/') c = L'\\';
    if (r.empty() || r.back() != L'\\') r += L'\\';
    return r;
}

bool PathInDir(const std::wstring& file, const std::wstring& dirNorm)
{
    if (file.size() < dirNorm.size()) return false;
    return CompareStringOrdinal(file.c_str(), (int)dirNorm.size(), dirNorm.c_str(), (int)dirNorm.size(), TRUE) == CSTR_EQUAL;
}

std::wstring FileNameOf(const std::wstring& path)
{
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}

// ================================================================ registry
static std::wstring RegRoot()
{
    wchar_t buf[512];
    DWORD n = GetEnvironmentVariableW(L"TRACKMIXER_REGKEY", buf, (DWORD)std::size(buf));
    if (n > 0 && n < std::size(buf)) return buf;
    return L"Software\\MPC Track Mixer";
}

static HKEY OpenKey(const wchar_t* sub, bool write)
{
    std::wstring p = RegRoot();
    if (sub && *sub) p += L"\\", p += sub;
    HKEY h = nullptr;
    LONG r = write ? RegCreateKeyExW(HKEY_CURRENT_USER, p.c_str(), 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &h, nullptr)
                   : RegOpenKeyExW(HKEY_CURRENT_USER, p.c_str(), 0, KEY_READ, &h);
    return r == ERROR_SUCCESS ? h : nullptr;
}

static bool ReadDword(const wchar_t* sub, const std::wstring& name, DWORD& out)
{
    HKEY h = OpenKey(sub, false);
    if (!h) return false;
    DWORD type = 0, v = 0, sz = sizeof(v);
    bool ok = RegQueryValueExW(h, name.c_str(), nullptr, &type, (BYTE*)&v, &sz) == ERROR_SUCCESS && type == REG_DWORD;
    RegCloseKey(h);
    if (ok) out = v;
    return ok;
}

static void WriteDword(const wchar_t* sub, const std::wstring& name, DWORD v)
{
    HKEY h = OpenKey(sub, true);
    if (!h) return;
    RegSetValueExW(h, name.c_str(), 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
    RegCloseKey(h);
}

namespace Settings {

static std::mutex g_folderLock;

int LastMode()
{
    DWORD v = MODE_OFF;
    ReadDword(nullptr, L"LastMode", v);
    return v < MODE_COUNT ? (int)v : MODE_OFF;
}

void SetLastMode(int m) { WriteDword(nullptr, L"LastMode", (DWORD)m); }

std::vector<FolderRule> Folders()
{
    std::lock_guard<std::mutex> g(g_folderLock);
    std::vector<FolderRule> out;
    HKEY h = OpenKey(nullptr, false);
    if (!h) return out;
    DWORD type = 0, sz = 0;
    if (RegQueryValueExW(h, L"Folders", nullptr, &type, nullptr, &sz) == ERROR_SUCCESS && type == REG_MULTI_SZ && sz > 0) {
        std::vector<wchar_t> buf(sz / sizeof(wchar_t) + 2, 0);
        if (RegQueryValueExW(h, L"Folders", nullptr, &type, (BYTE*)buf.data(), &sz) == ERROR_SUCCESS) {
            for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) {
                std::wstring e = p;
                size_t bar = e.find(L'|');
                if (bar == std::wstring::npos) continue;
                FolderRule r;
                r.mode = _wtoi(e.substr(0, bar).c_str());
                if (r.mode < 0 || r.mode >= MODE_COUNT) r.mode = MODE_ALL;
                r.path = e.substr(bar + 1);
                if (!r.path.empty()) out.push_back(r);
            }
        }
    }
    RegCloseKey(h);
    return out;
}

void SetFolders(const std::vector<FolderRule>& rules)
{
    std::lock_guard<std::mutex> g(g_folderLock);
    std::wstring blob;
    for (auto& r : rules) {
        blob += std::to_wstring(r.mode) + L"|" + r.path;
        blob.push_back(L'\0');
    }
    blob.push_back(L'\0');
    HKEY h = OpenKey(nullptr, true);
    if (!h) return;
    RegSetValueExW(h, L"Folders", 0, REG_MULTI_SZ, (const BYTE*)blob.data(), (DWORD)(blob.size() * sizeof(wchar_t)));
    RegCloseKey(h);
}

bool FolderModeFor(const std::wstring& file, int& mode)
{
    size_t best = 0;
    bool found = false;
    for (auto& r : Folders()) {
        std::wstring d = NormalizeDir(r.path);
        if (d.size() > best && PathInDir(file, d)) {
            best = d.size();
            mode = r.mode;
            found = true;
        }
    }
    return found;
}

float Volume(const std::wstring& key)
{
    DWORD v = 100;
    ReadDword(L"Volumes", key, v);
    return std::min<float>(MAX_GAIN, v / 100.0f);
}

void SetVolume(const std::wstring& key, float v)
{
    WriteDword(L"Volumes", key, (DWORD)std::lround(std::clamp(v, 0.0f, MAX_GAIN) * 100.0f));
}

int Selected(const std::wstring& key)
{
    DWORD v = 0;
    return ReadDword(L"Selection", key, v) ? (v ? 1 : 0) : -1;
}

void SetSelected(const std::wstring& key, bool on) { WriteDword(L"Selection", key, on ? 1 : 0); }

} // namespace Settings

// ================================================================ per-file memory: NTFS alternate data stream
// "<file>:MPCTrackMixer" holds a few lines of text. It travels with the file on NTFS
// (rename/move/copy in Explorer) and leaves no extra files around. File times are restored.
namespace FileState {

static const wchar_t* kStream = L":MPCTrackMixer";

bool Read(const std::wstring& file, int& mode, std::vector<std::wstring>& offKeys)
{
    HANDLE h = CreateFileW((file + kStream).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char buf[8192];
    DWORD got = 0;
    BOOL ok = ReadFile(h, buf, sizeof(buf) - 1, &got, nullptr);
    CloseHandle(h);
    if (!ok || got == 0) return false;
    buf[got] = 0;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, buf, (int)got, nullptr, 0);
    std::wstring text(wlen, 0);
    MultiByteToWideChar(CP_UTF8, 0, buf, (int)got, text.data(), wlen);

    bool haveMode = false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t e = text.find(L'\n', pos);
        if (e == std::wstring::npos) e = text.size();
        std::wstring line = text.substr(pos, e - pos);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (line.rfind(L"mode=", 0) == 0) {
            int m = _wtoi(line.c_str() + 5);
            if (m >= 0 && m < MODE_COUNT) { mode = m; haveMode = true; }
        } else if (line.rfind(L"off=", 0) == 0) {
            offKeys.push_back(line.substr(4));
        }
        pos = e + 1;
    }
    return haveMode;
}

bool Write(const std::wstring& file, int mode, const std::vector<std::wstring>& offKeys)
{
    if (file.empty()) return false;
    std::wstring text = L"mode=" + std::to_wstring(mode) + L"\n";
    for (auto& k : offKeys) text += L"off=" + k + L"\n";
    int len = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string utf8(len, 0);
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), utf8.data(), len, nullptr, nullptr);

    // keep the file's own times: writing a stream would otherwise bump "date modified"
    HANDLE hf = CreateFileW(file.c_str(), FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    FILETIME c{}, a{}, w{};
    bool haveTimes = hf != INVALID_HANDLE_VALUE && GetFileTime(hf, &c, &a, &w);

    bool ok = false;
    HANDLE hs = CreateFileW((file + kStream).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_ALWAYS, 0, nullptr);
    if (hs != INVALID_HANDLE_VALUE) {
        DWORD put = 0;
        ok = WriteFile(hs, utf8.data(), (DWORD)utf8.size(), &put, nullptr) && put == utf8.size();
        SetEndOfFile(hs);
        CloseHandle(hs);
    }
    if (haveTimes) SetFileTime(hf, &c, &a, &w);
    if (hf != INVALID_HANDLE_VALUE) CloseHandle(hf);
    return ok;
}

} // namespace FileState

// ================================================================ Session
Session::Session()
{
    for (int i = 0; i < MAX_TRACKS; i++) {
        sel[i] = true;
        vol[i] = 1.0f;
    }
}

static bool IsGenericTitle(const std::wstring& t)
{
    static const wchar_t* generic[] = { L"SoundHandler", L"SoundHandle", L"Sound Media Handler", L"Core Media Audio",
                                        L"Audio", L"Stereo", L"Mono", L"ISO Media file produced by Google Inc." };
    for (auto g : generic)
        if (_wcsicmp(t.c_str(), g) == 0) return true;
    return false;
}

static std::wstring Trim(std::wstring s)
{
    while (!s.empty() && iswspace(s.back())) s.pop_back();
    size_t b = 0;
    while (b < s.size() && iswspace(s[b])) b++;
    return s.substr(b);
}

// LAV Splitter names streams like "A: Track1 (aac lc, 48000 Hz, stereo)",
// "A: English [eng] (ac3, 48000 Hz, 5.1)" or, without a title, "A: aac lc, 48000 Hz, stereo, 191 kb/s".
static void ParseStreamName(const std::wstring& raw, std::wstring& title, std::wstring& lang)
{
    std::wstring s = raw;
    if (s.size() > 3 && s[1] == L':' && s[2] == L' ') s = s.substr(3);
    title.clear();
    lang.clear();
    // drop flags LAV appends after the codec info, e.g. "... (aac lc, 48000 Hz, stereo) [default]"
    size_t close = s.rfind(L')');
    if (close != std::wstring::npos && Trim(s.substr(close + 1)).rfind(L"[", 0) == 0) s = s.substr(0, close + 1);
    if (!s.empty() && s.back() == L')') {
        size_t p = s.rfind(L" (");
        if (p != std::wstring::npos) title = Trim(s.substr(0, p));
    }
    if (!title.empty() && title.back() == L']') {
        size_t b = title.rfind(L'[');
        if (b != std::wstring::npos) {
            lang = title.substr(b + 1, title.size() - b - 2);
            title = Trim(title.substr(0, b));
        }
    }
    if (IsGenericTitle(title)) title.clear();
}

void Session::Init(const std::wstring& filePath, IAMStreamSelect* splitter)
{
    path = filePath;
    tracks.clear();

    std::vector<std::wstring> titles, langs;
    int main = 0;
    DWORD n = 0;
    if (splitter && SUCCEEDED(splitter->Count(&n))) {
        for (DWORD i = 0; i < n && titles.size() < MAX_TRACKS; i++) {
            DWORD flags = 0, group = 0;
            LCID lcid = 0;
            WCHAR* name = nullptr;
            if (FAILED(splitter->Info((long)i, nullptr, &flags, &lcid, &group, &name, nullptr, nullptr))) continue;
            if (group == 1) {
                std::wstring t, l;
                ParseStreamName(name ? name : L"", t, l);
                if (flags & (AMSTREAMSELECTINFO_ENABLED | AMSTREAMSELECTINFO_EXCLUSIVE)) main = (int)titles.size();
                titles.push_back(t);
                langs.push_back(l);
            }
            if (name) CoTaskMemFree(name);
        }
    }

    for (size_t i = 0; i < titles.size(); i++) {
        TrackInfo t;
        bool dup = false;
        if (!titles[i].empty())
            for (size_t j = 0; j < titles.size(); j++)
                if (j != i && _wcsicmp(titles[i].c_str(), titles[j].c_str()) == 0) dup = true;
        wchar_t num[64];
        swprintf_s(num, S().trackN, (int)i + 1);
        if (titles[i].empty()) {
            t.key = L"#" + std::to_wstring(i + 1);
            t.name = num;
            if (!langs[i].empty()) t.name += L" [" + langs[i] + L"]";
        } else if (dup) {
            t.key = titles[i] + L" #" + std::to_wstring(i + 1);
            t.name = titles[i] + L" (" + std::to_wstring(i + 1) + L")";
        } else {
            t.key = titles[i];
            t.name = titles[i];
        }
        tracks.push_back(t);
    }
    mainIdx = main;

    int m = MODE_OFF;
    std::vector<std::wstring> off;
    bool own = FileState::Read(path, m, off);
    if (!own && !Settings::FolderModeFor(path, m)) m = Settings::LastMode();
    mode = m;
    for (size_t i = 0; i < tracks.size(); i++) {
        const auto& k = tracks[i].key;
        bool on = own ? std::find(off.begin(), off.end(), k) == off.end() : Settings::Selected(k) != 0;
        sel[i] = on;
        vol[i] = Settings::Volume(k);
    }
    SetSplitter(splitter);
}

void Session::SetSplitter(IAMStreamSelect* p)
{
    std::lock_guard<std::mutex> g(m_lock);
    m_splitter = p;
}

void Session::ReleaseSplitter()
{
    ComPtr<IAMStreamSelect> old;
    {
        std::lock_guard<std::mutex> g(m_lock);
        old.Swap(m_splitter);
    }
}

bool Session::RefreshMainTrack()
{
    ComPtr<IAMStreamSelect> ss;
    {
        std::lock_guard<std::mutex> g(m_lock);
        ss = m_splitter;
    }
    if (!ss) return false;
    DWORD n = 0;
    if (FAILED(ss->Count(&n))) return false;
    int audio = 0, main = -1;
    for (DWORD i = 0; i < n; i++) {
        DWORD flags = 0, group = 0;
        if (FAILED(ss->Info((long)i, nullptr, &flags, nullptr, &group, nullptr, nullptr, nullptr))) continue;
        if (group != 1) continue;
        if (flags & (AMSTREAMSELECTINFO_ENABLED | AMSTREAMSELECTINFO_EXCLUSIVE)) main = audio;
        audio++;
    }
    if (main < 0 || main == mainIdx.load()) return false;
    mainIdx = main;
    return true;
}

bool Session::Checked(int i) const
{
    if (i < 0 || i >= (int)tracks.size()) return false;
    return mode.load() == MODE_ALL ? true : sel[i].load();
}

float Session::GainFor(int i) const
{
    if (i < 0 || i >= (int)tracks.size()) return 0.0f;
    switch (mode.load()) {
    case MODE_ALL: return vol[i].load();
    case MODE_SELECTED: return sel[i].load() ? vol[i].load() : 0.0f;
    default: return i == mainIdx.load() ? 1.0f : 0.0f;
    }
}

void Session::SaveFileState()
{
    std::vector<std::wstring> off;
    for (size_t i = 0; i < tracks.size(); i++)
        if (!sel[i].load()) off.push_back(tracks[i].key);
    FileState::Write(path, mode.load(), off);
}

void Session::SetMode(int m)
{
    if (m < 0 || m >= MODE_COUNT) return;
    mode = m;
    Settings::SetLastMode(m);
    SaveFileState();
    changes++;
}

void Session::ToggleTrack(int i)
{
    if (i < 0 || i >= (int)tracks.size()) return;
    bool shown[MAX_TRACKS];
    for (size_t j = 0; j < tracks.size(); j++) shown[j] = Checked((int)j);
    shown[i] = !shown[i];
    for (size_t j = 0; j < tracks.size(); j++) sel[j] = shown[j];
    mode = MODE_SELECTED;
    Settings::SetSelected(tracks[i].key, shown[i]);
    Settings::SetLastMode(MODE_SELECTED);
    SaveFileState();
    changes++;
}

void Session::SetVolume(int i, float v, bool persist)
{
    if (i < 0 || i >= (int)tracks.size()) return;
    v = std::clamp(v, 0.0f, MAX_GAIN);
    vol[i] = v;
    if (persist) Settings::SetVolume(tracks[i].key, v);
    changes++;
}

void Session::ResetVolume(int i) { SetVolume(i, 1.0f, true); }

// ================================================================ active session
static std::mutex g_activeLock;
static std::shared_ptr<Session> g_active;

std::shared_ptr<Session> GetActiveSession()
{
    std::lock_guard<std::mutex> g(g_activeLock);
    return g_active;
}

void SetActiveSession(const std::shared_ptr<Session>& s)
{
    std::lock_guard<std::mutex> g(g_activeLock);
    g_active = s;
}

void ClearActiveSession(const Session* s)
{
    std::shared_ptr<Session> old;
    {
        std::lock_guard<std::mutex> g(g_activeLock);
        if (g_active.get() == s) old.swap(g_active);
    }
}
