// MPC Track Mixer - offline test: runs a file through LAV Splitter -> LAV Audio -> Track Mixer -> WAV writer
// as fast as possible and writes the mixed audio to a WAV file.
//
// usage: harness.exe <TrackMixer.ax> <media file> <out.wav> <mode 0|1|2> [seek seconds] [menu]
//   menu: prints the filter's menu entries (IAMStreamSelect) instead of running
#include <streams.h>
#include <mmreg.h>
#include <cstdio>
#include <string>
#include <vector>

static const GUID CLSID_TrackMixer = { 0x6fb109a4, 0xa059, 0x4983, { 0xbf, 0xae, 0xe0, 0x61, 0xdc, 0x0a, 0x5a, 0x3e } };
static const GUID CLSID_WavDump = { 0x6fb109a5, 0xa059, 0x4983, { 0xbf, 0xae, 0xe0, 0x61, 0xdc, 0x0a, 0x5a, 0x3e } };

// ---------------------------------------------------------------- minimal renderer writing a WAV file
class CWavDump : public CBaseRenderer {
public:
    CWavDump(HRESULT* phr) : CBaseRenderer(CLSID_WavDump, NAME("WavDump"), nullptr, phr) {}
    ~CWavDump() { Finish(); }
    bool Open(const wchar_t* path)
    {
        m_f = _wfopen(path, L"wb");
        return m_f != nullptr;
    }
    HRESULT CheckMediaType(const CMediaType* mt) override
    {
        if (mt->majortype != MEDIATYPE_Audio || mt->formattype != FORMAT_WaveFormatEx) return E_FAIL;
        return S_OK;
    }
    HRESULT SetMediaType(const CMediaType* mt) override
    {
        m_fmt.assign(mt->pbFormat, mt->pbFormat + mt->cbFormat);
        return S_OK;
    }
    HRESULT DoRenderSample(IMediaSample* s) override
    {
        if (!m_f) return S_OK;
        if (!m_header) WriteHeader();
        BYTE* p = nullptr;
        s->GetPointer(&p);
        long len = s->GetActualDataLength();
        fwrite(p, 1, len, m_f);
        m_bytes += len;
        REFERENCE_TIME t0 = 0, t1 = 0;
        if (SUCCEEDED(s->GetTime(&t0, &t1))) {
            if (m_first) {
                m_first = false;
                m_firstTime = t0;
                m_wall0 = GetTickCount64();
            }
            // pace like a real player (sped up m_speed times) so background decoding behaves as in playback
            if (m_speed > 0) {
                ULONGLONG due = m_wall0 + (ULONGLONG)((t0 - m_firstTime) / 10000 / m_speed);
                ULONGLONG now = GetTickCount64();
                if (due > now) Sleep((DWORD)(due - now));
            }
        }
        return S_OK;
    }
    // render immediately: no clock in this graph
    HRESULT ShouldDrawSampleNow(IMediaSample*, REFERENCE_TIME*, REFERENCE_TIME*) override { return S_OK; }
    void Finish()
    {
        if (!m_f) return;
        if (!m_header) WriteHeader();
        DWORD riff = (DWORD)(4 + 8 + m_fmt.size() + 8 + m_bytes);
        fseek(m_f, 4, SEEK_SET);
        fwrite(&riff, 4, 1, m_f);
        fseek(m_f, (long)(12 + 8 + m_fmt.size() + 4), SEEK_SET);
        DWORD data = (DWORD)m_bytes;
        fwrite(&data, 4, 1, m_f);
        fclose(m_f);
        m_f = nullptr;
    }
    REFERENCE_TIME m_firstTime = 0;
    double m_speed = 4.0;

private:
    ULONGLONG m_wall0 = 0;
    void WriteHeader()
    {
        m_header = true;
        DWORD fmtSize = (DWORD)m_fmt.size(), zero = 0;
        fwrite("RIFF", 1, 4, m_f);
        fwrite(&zero, 4, 1, m_f);
        fwrite("WAVEfmt ", 1, 8, m_f);
        fwrite(&fmtSize, 4, 1, m_f);
        fwrite(m_fmt.data(), 1, fmtSize, m_f);
        fwrite("data", 1, 4, m_f);
        fwrite(&zero, 4, 1, m_f);
    }
    FILE* m_f = nullptr;
    bool m_header = false, m_first = true;
    size_t m_bytes = 0;
    std::vector<BYTE> m_fmt;
};

static IPin* FindPin(IBaseFilter* f, PIN_DIRECTION dir, const wchar_t* nameHint)
{
    IEnumPins* e = nullptr;
    if (FAILED(f->EnumPins(&e))) return nullptr;
    IPin* p = nullptr;
    while (e->Next(1, &p, nullptr) == S_OK) {
        PIN_INFO pi;
        p->QueryPinInfo(&pi);
        if (pi.pFilter) pi.pFilter->Release();
        if (pi.dir == dir && (!nameHint || wcsstr(pi.achName, nameHint))) {
            e->Release();
            return p;
        }
        p->Release();
    }
    e->Release();
    return nullptr;
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 5) {
        fwprintf(stderr, L"usage: harness <TrackMixer.ax> <media> <out.wav> <mode> [seekSec] [menu]\n");
        return 2;
    }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const int mode = _wtoi(argv[4]);
    const double seek = argc > 5 ? _wtof(argv[5]) : 0.0;
    const bool menuOnly = argc > 6 && wcscmp(argv[6], L"menu") == 0;

    HMODULE dll = LoadLibraryW(argv[1]);
    if (!dll) { fwprintf(stderr, L"cannot load %s\n", argv[1]); return 1; }
    auto getCO = (HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**))GetProcAddress(dll, "DllGetClassObject");
    IClassFactory* cf = nullptr;
    if (!getCO || FAILED(getCO(CLSID_TrackMixer, IID_IClassFactory, (void**)&cf))) { fwprintf(stderr, L"no class factory\n"); return 1; }
    IBaseFilter* mixer = nullptr;
    cf->CreateInstance(nullptr, IID_IBaseFilter, (void**)&mixer);
    cf->Release();
    if (!mixer) { fwprintf(stderr, L"cannot create filter\n"); return 1; }

    IGraphBuilder* gb = nullptr;
    CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_IGraphBuilder, (void**)&gb);
    IBaseFilter* src = nullptr;
    HRESULT hr = gb->AddSourceFilter(argv[2], L"Source", &src);
    if (FAILED(hr)) { fwprintf(stderr, L"AddSourceFilter failed 0x%08X\n", hr); return 1; }
    gb->AddFilter(mixer, L"Track Mixer");
    HRESULT dhr = S_OK;
    CWavDump* dump = new CWavDump(&dhr);
    dump->AddRef();
    wchar_t sp[32];
    if (GetEnvironmentVariableW(L"HARNESS_SPEED", sp, 32)) dump->m_speed = _wtof(sp);   // 0 = as fast as possible
    if (!dump->Open(argv[3])) { fwprintf(stderr, L"cannot write %s\n", argv[3]); return 1; }
    gb->AddFilter(dump, L"WavDump");

    IPin* aout = FindPin(src, PINDIR_OUTPUT, L"Audio");
    IPin* min = FindPin(mixer, PINDIR_INPUT, nullptr);
    IPin* mout = FindPin(mixer, PINDIR_OUTPUT, nullptr);
    IPin* din = FindPin(dump, PINDIR_INPUT, nullptr);
    if (!aout || !min || !mout || !din) { fwprintf(stderr, L"pins missing\n"); return 1; }
    if (FAILED(hr = gb->Connect(aout, min))) { fwprintf(stderr, L"connect splitter->mixer failed 0x%08X\n", hr); return 1; }
    if (FAILED(hr = gb->Connect(mout, din))) { fwprintf(stderr, L"connect mixer->dump failed 0x%08X\n", hr); return 1; }

    IAMStreamSelect* ss = nullptr;
    mixer->QueryInterface(IID_IAMStreamSelect, (void**)&ss);
    DWORD n = 0;
    ss->Count(&n);
    if (menuOnly) {
        for (DWORD i = 0; i < n; i++) {
            DWORD flags = 0, group = 0;
            WCHAR* name = nullptr;
            ss->Info((long)i, nullptr, &flags, nullptr, &group, &name, nullptr, nullptr);
            wprintf(L"%2lu group=%04lX flags=%lu  %s\n", i, group, flags, name ? name : L"");
            CoTaskMemFree(name);
        }
        return 0;
    }
    ss->Enable(1 + mode, AMSTREAMSELECTENABLE_ENABLE);   // entries: 0 settings, 1..3 modes, then tracks
    if (argc > 6 && wcsncmp(argv[6], L"toggle", 6) == 0) // toggleN: flip track N (1-based) -> "mix selected"
        ss->Enable(1 + 3 + _wtoi(argv[6] + 6) - 1, AMSTREAMSELECTENABLE_ENABLE);
    if (argc > 6 && wcsncmp(argv[6], L"solo", 4) == 0) {  // soloN: only track N (1-based) is heard
        ss->Enable(1 + 1, AMSTREAMSELECTENABLE_ENABLE);  // "mix all": every track checked
        const int solo = _wtoi(argv[6] + 4);
        for (DWORD t = 1; t + 4 <= n; t++)
            if ((int)t != solo) ss->Enable(1 + 3 + t - 1, AMSTREAMSELECTENABLE_ENABLE);
    }

    IMediaFilter* mf = nullptr;
    gb->QueryInterface(IID_IMediaFilter, (void**)&mf);
    mf->SetSyncSource(nullptr);
    IMediaControl* mc = nullptr;
    gb->QueryInterface(IID_IMediaControl, (void**)&mc);
    IMediaEvent* me = nullptr;
    gb->QueryInterface(IID_IMediaEvent, (void**)&me);
    if (seek > 0) {
        IMediaSeeking* ms = nullptr;
        gb->QueryInterface(IID_IMediaSeeking, (void**)&ms);
        REFERENCE_TIME pos = (REFERENCE_TIME)(seek * 10000000.0);
        hr = ms->SetPositions(&pos, AM_SEEKING_AbsolutePositioning, nullptr, AM_SEEKING_NoPositioning);
        if (FAILED(hr)) fwprintf(stderr, L"seek failed 0x%08X\n", hr);
        ms->Release();
    }
    DWORD t0 = GetTickCount();
    mc->Run();
    long code = 0;
    me->WaitForCompletion(120000, &code);
    mc->Stop();
    dump->Finish();
    wprintf(L"done in %lu ms, event %ld, first sample time %.3f s\n", GetTickCount() - t0, code, dump->m_firstTime / 1e7);
    return 0;
}
