// MPC Track Mixer - the DirectShow filter.
// Copyright (c) 2026 MPC Track Mixer contributors. MIT License.
#include "Filter.h"
#include "Ui.h"
#include "Log.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

static const DWORD kGroupSettings = 0x7E00;
static const DWORD kGroupMode = 0x7E01;
static const DWORD kGroupTracks = 0x7E02;

CUnknown* WINAPI CTrackMixer::CreateInstance(LPUNKNOWN pUnk, HRESULT* phr)
{
    auto* p = new (std::nothrow) CTrackMixer(pUnk, phr);
    if (!p && phr) *phr = E_OUTOFMEMORY;
    return p;
}

CTrackMixer::CTrackMixer(LPUNKNOWN pUnk, HRESULT* phr)
    : CTransInPlaceFilter(NAME("Track Mixer"), pUnk, CLSID_TrackMixer, phr, true)
{
    Ui::FilterCreated();
}

CTrackMixer::~CTrackMixer()
{
    m_reader.Stop();
    std::shared_ptr<Session> s;
    {
        std::lock_guard<std::mutex> g(m_sesLock);
        s.swap(m_session);
    }
    if (s) {
        s->ReleaseSplitter();
        ClearActiveSession(s.get());
    }
    Ui::SessionChanged();
}

STDMETHODIMP CTrackMixer::NonDelegatingQueryInterface(REFIID riid, void** ppv)
{
    if (riid == IID_IAMStreamSelect) return GetInterface(static_cast<IAMStreamSelect*>(this), ppv);
    return CTransInPlaceFilter::NonDelegatingQueryInterface(riid, ppv);
}

// ---------------------------------------------------------------- formats
bool CTrackMixer::ParseFormat(const AM_MEDIA_TYPE& mt, Format& f)
{
    f = Format();
    if (mt.majortype != MEDIATYPE_Audio || mt.formattype != FORMAT_WaveFormatEx || !mt.pbFormat || mt.cbFormat < sizeof(WAVEFORMATEX))
        return false;
    const WAVEFORMATEX* wf = (const WAVEFORMATEX*)mt.pbFormat;
    bool isFloat = false, isPcm = false;
    if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mt.cbFormat >= sizeof(WAVEFORMATEXTENSIBLE)) {
        const WAVEFORMATEXTENSIBLE* wfe = (const WAVEFORMATEXTENSIBLE*)wf;
        isFloat = wfe->SubFormat == MEDIASUBTYPE_IEEE_FLOAT;
        isPcm = wfe->SubFormat == MEDIASUBTYPE_PCM;
    } else {
        isFloat = wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
        isPcm = wf->wFormatTag == WAVE_FORMAT_PCM;
    }
    const int bits = wf->wBitsPerSample;
    if (isFloat && bits != 32) return false;
    if (isPcm && bits != 16 && bits != 24 && bits != 32) return false;
    if (!isFloat && !isPcm) return false;
    if (wf->nChannels < 1 || wf->nChannels > 32 || wf->nSamplesPerSec < 1000) return false;
    if (wf->nBlockAlign != wf->nChannels * bits / 8) return false;
    f.ok = true;
    f.isFloat = isFloat;
    f.bits = bits;
    f.channels = wf->nChannels;
    f.rate = (int)wf->nSamplesPerSec;
    f.blockAlign = wf->nBlockAlign;
    return true;
}

HRESULT CTrackMixer::CheckInputType(const CMediaType* mt)
{
    Format f;
    return mt && ParseFormat(*mt, f) ? S_OK : VFW_E_TYPE_NOT_ACCEPTED;
}

HRESULT CTrackMixer::SetMediaType(PIN_DIRECTION dir, const CMediaType* mt)
{
    if (dir == PINDIR_INPUT && mt) {
        ParseFormat(*mt, m_fmt);
        m_needSeek = true;
        TmLog(L"input format: %s %d bit, %d ch, %d Hz", m_fmt.isFloat ? L"float" : L"pcm", m_fmt.bits, m_fmt.channels, m_fmt.rate);
    }
    return CTransInPlaceFilter::SetMediaType(dir, mt);
}

void CTrackMixer::ToFloat(const BYTE* p, int frames, float gain)
{
    const size_t n = (size_t)frames * m_fmt.channels;
    m_mix.resize(n);
    float* d = m_mix.data();
    if (gain == 0.0f) {
        std::fill(d, d + n, 0.0f);
        return;
    }
    if (m_fmt.isFloat) {
        const float* s = (const float*)p;
        for (size_t i = 0; i < n; i++) d[i] = s[i] * gain;
    } else if (m_fmt.bits == 16) {
        const int16_t* s = (const int16_t*)p;
        const float k = gain / 32768.0f;
        for (size_t i = 0; i < n; i++) d[i] = s[i] * k;
    } else if (m_fmt.bits == 24) {
        const float k = gain / 8388608.0f;
        for (size_t i = 0; i < n; i++, p += 3) {
            int32_t v = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8;
            d[i] = v * k;
        }
    } else {
        const int32_t* s = (const int32_t*)p;
        const double k = gain / 2147483648.0;
        for (size_t i = 0; i < n; i++) d[i] = (float)(s[i] * k);
    }
}

void CTrackMixer::FromFloat(BYTE* p, int frames)
{
    const size_t n = (size_t)frames * m_fmt.channels;
    const float* s = m_mix.data();
    if (m_fmt.isFloat) {
        float* d = (float*)p;
        for (size_t i = 0; i < n; i++) d[i] = std::clamp(s[i], -1.0f, 1.0f);
    } else if (m_fmt.bits == 16) {
        int16_t* d = (int16_t*)p;
        for (size_t i = 0; i < n; i++) d[i] = (int16_t)std::lround(std::clamp(s[i] * 32768.0f, -32768.0f, 32767.0f));
    } else if (m_fmt.bits == 24) {
        for (size_t i = 0; i < n; i++, p += 3) {
            int32_t v = (int32_t)std::lround(std::clamp(s[i] * 8388608.0f, -8388608.0f, 8388607.0f));
            p[0] = (BYTE)v;
            p[1] = (BYTE)(v >> 8);
            p[2] = (BYTE)(v >> 16);
        }
    } else {
        int32_t* d = (int32_t*)p;
        for (size_t i = 0; i < n; i++) d[i] = (int32_t)std::llround(std::clamp((double)s[i] * 2147483648.0, -2147483648.0, 2147483647.0));
    }
}

// ---------------------------------------------------------------- graph / file discovery
static int AudioEntries(IAMStreamSelect* ss)
{
    DWORD n = 0;
    if (FAILED(ss->Count(&n))) return 0;
    int audio = 0;
    for (DWORD i = 0; i < n; i++) {
        DWORD group = 0;
        if (SUCCEEDED(ss->Info((long)i, nullptr, nullptr, nullptr, &group, nullptr, nullptr, nullptr)) && group == 1) audio++;
    }
    return audio;
}

std::shared_ptr<Session> CTrackMixer::EnsureSession()
{
    std::lock_guard<std::mutex> g(m_sesLock);
    if (m_session) return m_session;
    if (!m_pGraph) return nullptr;

    ComPtr<IEnumFilters> ef;
    if (FAILED(m_pGraph->EnumFilters(&ef)) || !ef) return nullptr;
    std::wstring path;
    ComPtr<IAMStreamSelect> best;
    int bestScore = 0;
    for (;;) {
        ComPtr<IBaseFilter> f;
        if (ef->Next(1, &f, nullptr) != S_OK) break;
        if (f.Get() == static_cast<IBaseFilter*>(this)) continue;
        ComPtr<IFileSourceFilter> fs;
        bool isSource = SUCCEEDED(f.As(&fs));
        if (isSource && path.empty()) {
            LPOLESTR name = nullptr;
            AM_MEDIA_TYPE mt{};
            if (SUCCEEDED(fs->GetCurFile(&name, &mt)) && name) path = name;
            if (name) CoTaskMemFree(name);
            FreeMediaType(mt);
        }
        ComPtr<IAMStreamSelect> ss;
        if (SUCCEEDED(f.As(&ss))) {
            int audio = AudioEntries(ss.Get());
            int score = audio * 2 + (isSource ? 1 : 0);   // the splitter, not MPC's audio switcher
            if (audio > 0 && score > bestScore) {
                bestScore = score;
                best = ss;
            }
        }
    }
    if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return nullptr; // local files only
    auto s = std::make_shared<Session>();
    s->Init(path, best.Get());
    TmLog(L"session: %s, %d audio tracks, mode %d, main %d%s", path.c_str(), s->TrackCount(), s->mode.load(), s->mainIdx.load(),
          best ? L"" : L" (no splitter track list)");
    for (int i = 0; i < s->TrackCount(); i++) TmLog(L"  track %d: '%s' key '%s'", i, s->tracks[i].name.c_str(), s->tracks[i].key.c_str());
    m_session = s;
    SetActiveSession(s);
    Ui::SessionChanged();
    return s;
}

STDMETHODIMP CTrackMixer::JoinFilterGraph(IFilterGraph* pGraph, LPCWSTR pName)
{
    if (!pGraph) {
        m_reader.Stop();
        std::shared_ptr<Session> s;
        {
            std::lock_guard<std::mutex> g(m_sesLock);
            s.swap(m_session);
        }
        if (s) {
            s->ReleaseSplitter();
            ClearActiveSession(s.get());
            Ui::SessionChanged();
        }
    }
    return CTransInPlaceFilter::JoinFilterGraph(pGraph, pName);
}

// ---------------------------------------------------------------- streaming
HRESULT CTrackMixer::StartStreaming()
{
    EnsureSession();
    m_needSeek = true;
    m_warmup = 8;
    return CTransInPlaceFilter::StartStreaming();
}

HRESULT CTrackMixer::StopStreaming()
{
    m_reader.Stop();
    return CTransInPlaceFilter::StopStreaming();
}

HRESULT CTrackMixer::NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate)
{
    m_segStart = tStart;
    m_segRate = dRate > 0.0 ? dRate : 1.0;
    m_needSeek = true;
    m_warmup = 8;
    return CTransInPlaceFilter::NewSegment(tStart, tStop, dRate);
}

HRESULT CTrackMixer::EndFlush()
{
    m_needSeek = true;
    m_warmup = 8;
    return CTransInPlaceFilter::EndFlush();
}

HRESULT CTrackMixer::Transform(IMediaSample* pSample)
{
    AM_MEDIA_TYPE* pmt = nullptr;
    if (pSample->GetMediaType(&pmt) == S_OK && pmt) {
        ParseFormat(*pmt, m_fmt);
        DeleteMediaType(pmt);
        m_needSeek = true;
    }
    if (!m_fmt.ok) return S_OK;

    const long len = pSample->GetActualDataLength();
    const int frames = len / m_fmt.blockAlign;
    REFERENCE_TIME t0 = 0, t1 = 0;
    int64_t frame = m_nextFrame;
    if (SUCCEEDED(pSample->GetTime(&t0, &t1))) {
        double media = (double)m_segStart + (double)t0 * m_segRate;
        frame = (int64_t)std::llround(media * m_fmt.rate / 10000000.0);
    }
    const bool jumped = std::llabs(frame - m_nextFrame) > m_fmt.rate / 2;
    m_nextFrame = frame + frames;

    std::shared_ptr<Session> ses;
    {
        std::lock_guard<std::mutex> g(m_sesLock);
        ses = m_session;
    }
    if (!ses || !ses->Mixing() || frames <= 0) return S_OK;

    if (!m_reader.Matches(ses->path, m_fmt.rate, m_fmt.channels)) {
        m_reader.Start(ses->path, m_fmt.rate, m_fmt.channels, ses->TrackCount());
        m_needSeek = true;
    }
    if (m_needSeek || jumped) {
        // after a seek the segment starts where the player's splitter was sent: send ours to the same spot
        const double t = (double)frame * 10000000.0 / m_fmt.rate;
        const bool nearSeg = m_needSeek && std::fabs(t - (double)m_segStart) < 10000000.0;
        m_reader.Seek(frame, nearSeg ? m_segStart : -1);
        m_needSeek = false;
    }

    const int count = std::min(ses->TrackCount(), MAX_TRACKS);
    float gains[MAX_TRACKS] = {};
    for (int i = 0; i < count; i++) gains[i] = ses->GainFor(i);
    const int main = std::clamp(ses->mainIdx.load(), 0, std::max(count - 1, 0));

    BYTE* p = nullptr;
    if (FAILED(pSample->GetPointer(&p)) || !p) return S_OK;
    if (m_reader.NeedsCalibration()) {
        // hand the player's own decode of the main track over once, so the added tracks can be lined up with it
        ToFloat(p, frames, 1.0f);
        m_reader.Feed(frame, m_mix.data(), frames, main);
        if (gains[main] != 1.0f)
            for (float& v : m_mix) v *= gains[main];
    } else {
        ToFloat(p, frames, gains[main]);
    }
    // right after start/seek the graph is still prerolling, so waiting for the decoder is harmless;
    // during playback (e.g. mixing switched on mid-file) never stall the audio for long
    const DWORD wait = m_warmup > 0 ? 400 : 25;
    bool full = m_reader.Mix(frame, frames, m_mix.data(), gains, count, main, wait);
    if (m_warmup > 0 && (full || --m_warmup == 0)) m_warmup = 0;
    FromFloat(p, frames);
    return S_OK;
}

// ---------------------------------------------------------------- IAMStreamSelect (menu)
STDMETHODIMP CTrackMixer::Count(DWORD* pcStreams)
{
    if (!pcStreams) return E_POINTER;
    auto s = EnsureSession();
    *pcStreams = s ? (DWORD)(1 + MODE_COUNT + s->TrackCount()) : 1;
    return S_OK;
}

STDMETHODIMP CTrackMixer::Info(long lIndex, AM_MEDIA_TYPE** ppmt, DWORD* pdwFlags, LCID* plcid, DWORD* pdwGroup,
                               WCHAR** ppszName, IUnknown** ppObject, IUnknown** ppUnk)
{
    std::shared_ptr<Session> s;
    {
        std::lock_guard<std::mutex> g(m_sesLock);
        s = m_session;
    }
    const long total = s ? 1 + MODE_COUNT + s->TrackCount() : 1;
    if (lIndex < 0 || lIndex >= total) return S_FALSE;

    std::wstring name;
    DWORD flags = 0, group = 0;
    if (lIndex == 0) {
        name = S().settingsItem;
        group = kGroupSettings;
    } else if (lIndex <= MODE_COUNT) {
        int m = lIndex - 1;
        name = S().mode[m];
        group = kGroupMode;
        if (s->mode.load() == m) flags = AMSTREAMSELECTINFO_ENABLED | AMSTREAMSELECTINFO_EXCLUSIVE;
    } else {
        int t = lIndex - 1 - MODE_COUNT;
        name = s->tracks[t].name;
        group = kGroupTracks;
        if (s->Checked(t)) flags = AMSTREAMSELECTINFO_ENABLED;
    }

    if (ppmt) *ppmt = nullptr;
    if (pdwFlags) *pdwFlags = flags;
    if (plcid) *plcid = 0;
    if (pdwGroup) *pdwGroup = group;
    if (ppObject) *ppObject = nullptr;
    if (ppUnk) *ppUnk = nullptr;
    if (ppszName) {
        size_t bytes = (name.size() + 1) * sizeof(WCHAR);
        *ppszName = (WCHAR*)CoTaskMemAlloc(bytes);
        if (!*ppszName) return E_OUTOFMEMORY;
        memcpy(*ppszName, name.c_str(), bytes);
    }
    return S_OK;
}

STDMETHODIMP CTrackMixer::Enable(long lIndex, DWORD dwFlags)
{
    if (!(dwFlags & AMSTREAMSELECTENABLE_ENABLE)) return S_OK;
    if (lIndex == 0) {
        Ui::OpenSettings();
        return S_OK;
    }
    std::shared_ptr<Session> s;
    {
        std::lock_guard<std::mutex> g(m_sesLock);
        s = m_session;
    }
    if (!s) return E_UNEXPECTED;
    if (lIndex <= MODE_COUNT) {
        s->SetMode(lIndex - 1);
    } else {
        int t = lIndex - 1 - MODE_COUNT;
        if (t >= s->TrackCount()) return E_INVALIDARG;
        s->ToggleTrack(t);
    }
    Ui::SessionChanged();
    return S_OK;
}
