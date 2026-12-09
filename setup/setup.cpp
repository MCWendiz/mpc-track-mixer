// MPC Track Mixer setup: one click installs the filter into MPC-HC and says so in a message box.
// "/uninstall" removes it again (Windows' "Installed apps" calls it that way).
// Copyright (c) 2026 MPC Track Mixer contributors. MIT License.
#include <windows.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <string>
#include <vector>
#include "setup.h"

static const wchar_t* kTitle = L"MPC Track Mixer";
static const wchar_t* kClsid = L"{6FB109A4-A059-4983-BFAE-E061DC0A5A3E}";
static const wchar_t* kFilters = L"Software\\MPC-HC\\MPC-HC\\Filters";
static const wchar_t* kSettings = L"Software\\MPC Track Mixer";
static const wchar_t* kUninstall = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\MPC Track Mixer";

static bool g_silent;   // /silent: no windows, the exit code tells the result

static bool Ru() { return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN; }
static const wchar_t* T(const wchar_t* ru, const wchar_t* en) { return Ru() ? ru : en; }
static int Box(const std::wstring& text, UINT flags)
{
    if (g_silent) {
        switch (flags & MB_TYPEMASK) {
        case MB_YESNO: return IDYES;
        case MB_RETRYCANCEL: return IDCANCEL;
        default: return IDOK;
        }
    }
    return MessageBoxW(nullptr, text.c_str(), kTitle, flags | MB_SETFOREGROUND);
}

static bool MpcRunning()
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe = { sizeof(pe) };
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe))
        found = _wcsicmp(pe.szExeFile, L"mpc-hc64.exe") == 0 || _wcsicmp(pe.szExeFile, L"mpc-hc.exe") == 0;
    CloseHandle(snap);
    return found;
}

// MPC-HC rewrites its settings when it exits, so it has to be closed while we change them.
static bool MpcClosed()
{
    while (MpcRunning())
        if (Box(T(L"Закройте MPC-HC и нажмите «Повторить».", L"Please close MPC-HC and press Retry."), MB_RETRYCANCEL | MB_ICONWARNING) != IDRETRY)
            return false;
    return true;
}

static std::wstring InstallDir()
{
    PWSTR p = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) dir = std::wstring(p) + L"\\MPC Track Mixer";
    CoTaskMemFree(p);
    return dir;
}

static bool SaveResource(int id, const std::wstring& path)
{
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA);
    HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
    const void* data = g ? LockResource(g) : nullptr;
    const DWORD size = r ? SizeofResource(nullptr, r) : 0;
    if (!data || !size) return false;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(f, data, size, &written, nullptr) && written == size;
    CloseHandle(f);
    return ok;
}

// ---------------------------------------------------------------- registry
static std::wstring GetString(HKEY k, const wchar_t* name)
{
    wchar_t buf[1024] = {};
    DWORD size = sizeof(buf) - sizeof(wchar_t), type = 0;
    if (RegQueryValueExW(k, name, nullptr, &type, (BYTE*)buf, &size) != ERROR_SUCCESS || type != REG_SZ) return L"";
    return buf;
}

static void SetString(HKEY k, const wchar_t* name, const std::wstring& v)
{
    RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
}

static void SetDword(HKEY k, const wchar_t* name, DWORD v) { RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE*)&v, sizeof(v)); }

static bool KeyExists(const std::wstring& path)
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    RegCloseKey(k);
    return true;
}

static std::wstring EntryPath(const std::wstring& base, int i)
{
    wchar_t num[16];
    swprintf_s(num, L"\\%04d", i);
    return base + num;
}

static bool IsOurs(const std::wstring& path)
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    const bool ours = _wcsicmp(GetString(k, L"CLSID").c_str(), kClsid) == 0;
    RegCloseKey(k);
    return ours;
}

static bool AddFilter(const std::wstring& base, const std::wstring& axPath)
{
    // reuse our entry if it is there, otherwise take the first free number (MPC-HC stops reading at a gap)
    int i = 0;
    while (KeyExists(EntryPath(base, i)) && !IsOurs(EntryPath(base, i))) i++;
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, EntryPath(base, i).c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return false;
    SetDword(k, L"SourceType", 1);   // external file
    SetDword(k, L"Enabled", 1);
    SetString(k, L"Name", L"Track Mixer");
    SetString(k, L"CLSID", kClsid);
    SetString(k, L"Path", axPath);
    SetDword(k, L"LoadType", 0);     // Prefer
    SetDword(k, L"Merit", 0x00200001);
    const wchar_t* types[] = { L"{73647561-0000-0010-8000-00AA00389B71}", L"{00000001-0000-0010-8000-00AA00389B71}",
                               L"{73647561-0000-0010-8000-00AA00389B71}", L"{00000003-0000-0010-8000-00AA00389B71}" };
    for (int t = 0; t < 4; t++) {
        wchar_t name[16];
        swprintf_s(name, L"org%04d", t);
        SetString(k, name, types[t]);
        swprintf_s(name, L"mod%04d", t);
        SetString(k, name, types[t]);
    }
    RegCloseKey(k);
    return true;
}

static void RemoveFilter(const std::wstring& base)
{
    std::vector<int> all;
    for (int i = 0; KeyExists(EntryPath(base, i)); i++) all.push_back(i);
    int next = 0;
    for (int i : all) {
        const std::wstring p = EntryPath(base, i);
        if (IsOurs(p)) {
            RegDeleteTreeW(HKEY_CURRENT_USER, p.c_str());
            continue;
        }
        if (i != next) {   // close the gap: MPC-HC stops reading at the first missing number
            HKEY src, dst;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, p.c_str(), 0, KEY_READ, &src) == ERROR_SUCCESS) {
                if (RegCreateKeyExW(HKEY_CURRENT_USER, EntryPath(base, next).c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &dst, nullptr) ==
                    ERROR_SUCCESS) {
                    RegCopyTreeW(src, nullptr, dst);
                    RegCloseKey(dst);
                }
                RegCloseKey(src);
                RegDeleteTreeW(HKEY_CURRENT_USER, p.c_str());
            }
        }
        next++;
    }
}

// ---------------------------------------------------------------- install / uninstall
static int Install()
{
    if (!MpcClosed()) return 1;
    const std::wstring dir = InstallDir();
    if (dir.empty()) return 1;
    CreateDirectoryW(dir.c_str(), nullptr);

    struct Arch {
        const wchar_t* name;
        int res;
    } arches[] = { { L"x64", IDR_AX_X64 }, { L"x86", IDR_AX_X86 } };
    int done = 0;
    for (const Arch& a : arches) {
        const std::wstring base = std::wstring(kFilters) + L"\\" + a.name;
        // 64-bit MPC-HC always; 32-bit only if one has saved its filter list on this PC
        if (wcscmp(a.name, L"x86") == 0 && !KeyExists(base)) continue;
        const std::wstring sub = dir + L"\\" + a.name, ax = sub + L"\\TrackMixer.ax";
        CreateDirectoryW(sub.c_str(), nullptr);
        if (!SaveResource(a.res, ax)) {
            Box(std::wstring(T(L"Не удалось записать файл:\n", L"Could not write:\n")) + ax, MB_OK | MB_ICONERROR);
            return 1;
        }
        if (!AddFilter(base, ax)) {
            Box(T(L"Не удалось изменить настройки MPC-HC.", L"Could not change MPC-HC's settings."), MB_OK | MB_ICONERROR);
            return 1;
        }
        done++;
    }
    DeleteFileW((dir + L"\\TrackMixer.ax").c_str());   // where an early version kept it

    // keep a copy of this program as the uninstaller and list it in Windows' "Installed apps"
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const std::wstring uninst = dir + L"\\uninstall.exe";
    if (_wcsicmp(self, uninst.c_str()) != 0) CopyFileW(self, uninst.c_str(), FALSE);
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kUninstall, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) == ERROR_SUCCESS) {
        SetString(k, L"DisplayName", L"MPC Track Mixer");
        SetString(k, L"DisplayVersion", TM_SETUP_VERSION);
        SetString(k, L"Publisher", L"MPC Track Mixer");
        SetString(k, L"InstallLocation", dir);
        SetString(k, L"DisplayIcon", uninst);
        SetString(k, L"UninstallString", L"\"" + uninst + L"\" /uninstall");
        SetDword(k, L"NoModify", 1);
        SetDword(k, L"NoRepair", 1);
        SetDword(k, L"EstimatedSize", 1024);
        RegCloseKey(k);
    }

    Box(T(L"MPC Track Mixer " TM_SETUP_VERSION L" установлен.\n\n"
          L"Откройте видео в MPC-HC и выберите режим:\nВоспроизведение → Фильтры → Track Mixer.",
          L"MPC Track Mixer " TM_SETUP_VERSION L" is installed.\n\n"
          L"Open a video in MPC-HC and pick a mode:\nPlay → Filters → Track Mixer."),
        MB_OK | MB_ICONINFORMATION);
    return 0;
}

static int Uninstall()
{
    if (Box(T(L"Удалить MPC Track Mixer?\nНастройки плагина (папки, громкости дорожек) тоже будут удалены.",
              L"Remove MPC Track Mixer?\nIts settings (folders, track volumes) are removed too."),
            MB_YESNO | MB_ICONQUESTION) != IDYES)
        return 1;
    if (!MpcClosed()) return 1;
    RemoveFilter(std::wstring(kFilters) + L"\\x64");
    RemoveFilter(std::wstring(kFilters) + L"\\x86");
    RegDeleteTreeW(HKEY_CURRENT_USER, kSettings);
    RegDeleteTreeW(HKEY_CURRENT_USER, kUninstall);

    // this program runs from the folder being removed: let a hidden cmd delete it once we have exited
    const std::wstring dir = InstallDir();
    if (!dir.empty()) {
        DeleteFileW((dir + L"\\x64\\TrackMixer.ax").c_str());
        DeleteFileW((dir + L"\\x86\\TrackMixer.ax").c_str());
        std::wstring cmd = L"cmd.exe /c ping -n 3 127.0.0.1 >nul & rmdir /s /q \"" + dir + L"\"";
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi = {};
        wchar_t sys[MAX_PATH];
        GetSystemDirectoryW(sys, MAX_PATH);
        if (CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, sys, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    Box(T(L"MPC Track Mixer удалён.", L"MPC Track Mixer has been removed."), MB_OK | MB_ICONINFORMATION);
    return 0;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR cmd, int)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninstall = cmd && (wcsstr(cmd, L"/uninstall") || wcsstr(cmd, L"-uninstall"));
    g_silent = cmd && (wcsstr(cmd, L"/silent") || wcsstr(cmd, L"/S") || wcsstr(cmd, L"-silent"));
    return uninstall ? Uninstall() : Install();
}
