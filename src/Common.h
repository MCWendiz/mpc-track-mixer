// MPC Track Mixer - plays several audio tracks of one file at the same time in MPC-HC.
// Copyright (c) 2026 MPC Track Mixer contributors. MIT License.
#pragma once

#include <streams.h>
#include <mmreg.h>
#include <wrl/client.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

// {6FB109A4-A059-4983-BFAE-E061DC0A5A3E}
static const GUID CLSID_TrackMixer = { 0x6fb109a4, 0xa059, 0x4983, { 0xbf, 0xae, 0xe0, 0x61, 0xdc, 0x0a, 0x5a, 0x3e } };

#define TM_FILTER_NAME L"Track Mixer"
#define TM_VERSION_STR L"1.0.0"

enum MixMode { MODE_OFF = 0, MODE_ALL = 1, MODE_SELECTED = 2, MODE_COUNT = 3 };

static const int MAX_TRACKS = 32;
static const float MAX_GAIN = 2.0f; // sliders go up to 200 %

// ---------------------------------------------------------------- strings
struct Strings {
    const wchar_t* settingsItem;   // menu: open settings
    const wchar_t* mode[MODE_COUNT];
    const wchar_t* trackN;         // "Track %d"
    const wchar_t* settingsTitle;
    const wchar_t* noFile;
    const wchar_t* oneTrack;
    const wchar_t* sectionMode;
    const wchar_t* sectionTracks;
    const wchar_t* sectionFolders;
    const wchar_t* addFolder;
    const wchar_t* dropHint;
    const wchar_t* foldersHint;
    const wchar_t* noFolders;
    const wchar_t* modeForFolder;
    const wchar_t* remove;
    const wchar_t* resetHint;
};
const Strings& S();

// ---------------------------------------------------------------- helpers
std::wstring NormalizeDir(const std::wstring& path);   // full path, lower-case-insensitive compare form kept, trailing '\'
bool PathInDir(const std::wstring& file, const std::wstring& dirNorm);
std::wstring FileNameOf(const std::wstring& path);
