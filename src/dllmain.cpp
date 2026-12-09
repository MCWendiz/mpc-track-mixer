// MPC Track Mixer - DLL entry points and DirectShow registration.
// Copyright (c) 2026 MPC Track Mixer contributors. MIT License.
#include "Filter.h"

static const AMOVIESETUP_MEDIATYPE sudPinTypes[] = {
    { &MEDIATYPE_Audio, &MEDIASUBTYPE_PCM },
    { &MEDIATYPE_Audio, &MEDIASUBTYPE_IEEE_FLOAT },
};

static const AMOVIESETUP_PIN sudPins[] = {
    { (LPWSTR)L"Input", FALSE, FALSE, FALSE, FALSE, &CLSID_NULL, nullptr, (UINT)std::size(sudPinTypes), sudPinTypes },
    { (LPWSTR)L"Output", FALSE, TRUE, FALSE, FALSE, &CLSID_NULL, nullptr, (UINT)std::size(sudPinTypes), sudPinTypes },
};

// MERIT_DO_NOT_USE: other players never pick it up on their own; MPC-HC loads it from its External Filters list.
static const AMOVIESETUP_FILTER sudFilter = { &CLSID_TrackMixer, TM_FILTER_NAME, MERIT_DO_NOT_USE, (UINT)std::size(sudPins), sudPins };

CFactoryTemplate g_Templates[] = {
    { TM_FILTER_NAME, &CLSID_TrackMixer, CTrackMixer::CreateInstance, nullptr, &sudFilter },
};
int g_cTemplates = (int)std::size(g_Templates);

STDAPI DllRegisterServer() { return AMovieDllRegisterServer2(TRUE); }
STDAPI DllUnregisterServer() { return AMovieDllRegisterServer2(FALSE); }

extern "C" BOOL WINAPI DllEntryPoint(HINSTANCE, ULONG, LPVOID);

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID reserved)
{
    return DllEntryPoint((HINSTANCE)hModule, reason, reserved);
}
