// MPC Track Mixer - user interface languages: the same ones MPC-HC is translated into.
// Copyright (c) 2026 MPC Track Mixer contributors. MIT License.
#pragma once
#include <windows.h>

struct Strings {
    // the plugin: MPC-HC's Play → Filters → Track Mixer menu and the settings window
    const wchar_t* settingsItem;
    const wchar_t* mode[3];        // off, mix all, mix selected
    const wchar_t* trackN;         // name of an untitled track, %d is its number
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
    const wchar_t* resetHint;
    // the setup's message boxes
    const wchar_t* closeMpc;
    const wchar_t* writeFailed;
    const wchar_t* regFailed;
    const wchar_t* installed;      // %s is the version
    const wchar_t* howTo;          // followed by MPC-HC's "Play → Filters → Track Mixer"
    const wchar_t* removeAsk;
    const wchar_t* removed;
};

struct Language {
    const char* code;              // as in MPC-HC's Lang\mpcresources.<code>.dll
    const wchar_t* font;           // user interface font, nullptr for Segoe UI
    bool rtl;
    const wchar_t* menuPlay;       // MPC-HC's own captions of its Play menu
    const wchar_t* menuFilters;    // and of the Filters submenu in it
    Strings s;
};

// MPC-HC's interface language (its "InterfaceLanguage" setting), else Windows' display language, else English.
// TRACKMIXER_LANG=<code> overrides it, for testing.
const Language& CurrentLanguage();
