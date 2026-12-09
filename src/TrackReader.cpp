// MPC Track Mixer - decodes the other audio tracks of the playing file, ahead of playback.
// Copyright (c) 2026 MPC Track Mixer contributors. MIT License.
#include "TrackReader.h"
#include "Log.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <shlwapi.h>
#include <algorithm>
#include <chrono>
#include <cmath>

using namespace std::chrono;

static const int kLeadSeconds = 2;
static const int kCalMaxAttempts = 40;

// {B98D13E7-55DB-4385-A33D-09FD1BA26338}
static const GUID CLSID_LAVSplitterSource = { 0xB98D13E7, 0x55DB, 0x4385, { 0xA3, 0x3D, 0x09, 0xFD, 0x1B, 0xA2, 0x63, 0x38 } };
// {E8E73B6B-4CB3-44A4-BE99-4F7BCB96E491}
static const GUID CLSID_LAVAudio = { 0xE8E73B6B, 0x4CB3, 0x44A4, { 0xBE, 0x99, 0x4F, 0x7B, 0xCB, 0x96, 0xE4, 0x91 } };

// ================================================================ sink at the end of a private LAV graph
class CTrackSinkPin : public CBaseInputPin {
public:
    CTrackSinkPin(CBaseFilter* f, CCritSec* lock, HRESULT* phr, TrackReader* r, int track)
        : CBaseInputPin(NAME("Track Mixer sink pin"), f, lock, phr, L"In"), m_r(r), m_track(track) {}
    HRESULT CheckMediaType(const CMediaType* mt) override
    {
        return mt && TrackReader::SinkAccepts(*mt) ? S_OK : VFW_E_TYPE_NOT_ACCEPTED;
    }
    HRESULT SetMediaType(const CMediaType* mt) override
    {
        HRESULT hr = CBaseInputPin::SetMediaType(mt);
        if (SUCCEEDED(hr)) m_r->SinkFormat(m_track, *mt);
        return hr;
    }
    STDMETHODIMP Receive(IMediaSample* s) override
    {
        HRESULT hr = CBaseInputPin::Receive(s);
        if (hr != S_OK) return hr;
        return m_r->SinkReceive(m_track, s, this);
    }
    STDMETHODIMP EndOfStream() override
    {
        m_r->SinkEndOfStream(m_track);
        return S_OK;
    }
    STDMETHODIMP BeginFlush() override
    {
        HRESULT hr = CBaseInputPin::BeginFlush();
        m_r->SinkBeginFlush(m_track);
        return hr;
    }
    STDMETHODIMP EndFlush() override { return CBaseInputPin::EndFlush(); }
    STDMETHODIMP NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double rate) override
    {
        CBaseInputPin::NewSegment(tStart, tStop, rate);
        m_r->SinkNewSegment(m_track, tStart, rate);
        return S_OK;
    }
    bool Flushing() { return IsFlushing() != FALSE; }

private:
    TrackReader* m_r;
    int m_track;
};

class CTrackSink : public CBaseFilter {
public:
    CTrackSink(TrackReader* r, int track, HRESULT* phr)
        : CBaseFilter(NAME("Track Mixer sink"), nullptr, &m_csFilter, GUID_NULL), m_pin(this, &m_csFilter, phr, r, track) {}
    int GetPinCount() override { return 1; }
    CBasePin* GetPin(int n) override { return n == 0 ? &m_pin : nullptr; }

private:
    CCritSec m_csFilter;
    CTrackSinkPin m_pin;
};

// ================================================================ common
static bool ParseWave(const AM_MEDIA_TYPE& mt, bool& isFloat, int& bits, int& ch, int& rate, DWORD& mask, int& blockAlign)
{
    if (mt.majortype != MEDIATYPE_Audio || mt.formattype != FORMAT_WaveFormatEx || !mt.pbFormat || mt.cbFormat < sizeof(WAVEFORMATEX))
        return false;
    const WAVEFORMATEX* wf = (const WAVEFORMATEX*)mt.pbFormat;
    bool f = false, pcm = false;
    mask = 0;
    if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mt.cbFormat >= sizeof(WAVEFORMATEXTENSIBLE)) {
        const WAVEFORMATEXTENSIBLE* x = (const WAVEFORMATEXTENSIBLE*)wf;
        f = x->SubFormat == MEDIASUBTYPE_IEEE_FLOAT;
        pcm = x->SubFormat == MEDIASUBTYPE_PCM;
        mask = x->dwChannelMask;
    } else {
        f = wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
        pcm = wf->wFormatTag == WAVE_FORMAT_PCM;
    }
    bits = wf->wBitsPerSample;
    if (f ? bits != 32 : (!pcm || (bits != 16 && bits != 24 && bits != 32))) return false;
    if (wf->nChannels < 1 || wf->nChannels > 32 || wf->nSamplesPerSec < 1000 || wf->nBlockAlign != wf->nChannels * bits / 8) return false;
    isFloat = f;
    ch = wf->nChannels;
    rate = (int)wf->nSamplesPerSec;
    blockAlign = wf->nBlockAlign;
    return true;
}

static void SamplesToFloat(const BYTE* p, size_t n, bool isFloat, int bits, std::vector<float>& out)
{
    out.resize(n);
    float* d = out.data();
    if (isFloat) {
        memcpy(d, p, n * sizeof(float));
    } else if (bits == 16) {
        const int16_t* s = (const int16_t*)p;
        for (size_t i = 0; i < n; i++) d[i] = s[i] * (1.0f / 32768.0f);
    } else if (bits == 24) {
        for (size_t i = 0; i < n; i++, p += 3)
            d[i] = ((int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8) * (1.0f / 8388608.0f);
    } else {
        const int32_t* s = (const int32_t*)p;
        for (size_t i = 0; i < n; i++) d[i] = (float)(s[i] * (1.0 / 2147483648.0));
    }
}

void TrackReader::Start(const std::wstring& path, int outRate, int outCh, int trackCount)
{
    Stop();
    std::lock_guard<std::mutex> g(m_lock);
    const bool sameFile = _wcsicmp(m_path.c_str(), path.c_str()) == 0 && m_outRate == outRate;
    m_path = path;
    m_outRate = outRate > 0 ? outRate : 48000;
    m_outCh = outCh > 0 ? outCh : 2;
    m_trackCount = std::clamp(trackCount, 0, MAX_TRACKS);
    m_backend = B_NONE;
    m_stop = false;
    m_ready = m_failed = false;
    m_seekPending = false;
    m_seekFrame = 0;
    m_seekGen++;
    m_consumer = 0;
    m_fifos.clear();
    m_lav.clear();
    m_lav.resize(m_trackCount);
    m_want.assign(m_trackCount, 0);
    if (!sameFile) {   // the decoder offset is a property of the file: keep it when only restarting
        m_calibrated = false;
        m_calAttempts = 0;
        m_shift = 0;
    }
    m_calRef.clear();
    m_thread = std::thread(&TrackReader::ThreadProc, this);
}

void TrackReader::Stop()
{
    {
        std::lock_guard<std::mutex> g(m_lock);
        m_stop = true;
    }
    m_cvWorker.notify_all();
    m_cvData.notify_all();
    m_cvSink.notify_all();
    if (m_thread.joinable()) m_thread.join();
    std::lock_guard<std::mutex> g(m_lock);
    m_fifos.clear();
    m_ready = false;
}

bool TrackReader::Matches(const std::wstring& path, int outRate, int outCh) const
{
    std::lock_guard<std::mutex> g(m_lock);
    return m_thread.joinable() && !m_failed && m_outRate == outRate && m_outCh == outCh &&
           _wcsicmp(m_path.c_str(), path.c_str()) == 0;
}

bool TrackReader::NeedsCalibration() const
{
    std::lock_guard<std::mutex> g(m_lock);
    return m_thread.joinable() && m_backend == B_MF && !m_calibrated;
}

void TrackReader::SeekLocked(int64_t frame, REFERENCE_TIME exact)
{
    m_seekPending = true;
    m_seekFrame = std::max<int64_t>(0, frame);
    // seek our splitters to exactly where the player's went: with millisecond timestamps (MKV) a different
    // target can land on a different packet and shift the track by a fraction of a millisecond
    m_seekTime = exact >= 0 ? exact : (REFERENCE_TIME)((double)m_seekFrame * 10000000.0 / m_outRate);
    m_seekGen++;
    m_consumer = m_seekFrame;
    for (auto& f : m_fifos) {
        f.data.clear();
        f.head = 0;
        f.started = false;
        f.eos = false;
    }
    for (auto& l : m_lav) {
        l.waitSeg = true;
        l.flushSeen = false;
    }
    m_calRef.clear();
    m_cvWorker.notify_all();
    m_cvSink.notify_all();
}

void TrackReader::Seek(int64_t frame, REFERENCE_TIME exact)
{
    std::lock_guard<std::mutex> g(m_lock);
    SeekLocked(frame, exact);
}

void TrackReader::Trim(Fifo& f, int64_t keepFrom)
{
    if (!f.started) return;
    int64_t drop = std::min(keepFrom - f.start, f.Frames(m_outCh));
    if (drop <= 0) return;
    f.head += (size_t)drop * m_outCh;
    f.start += drop;
    if (f.head > 65536 && f.head * 2 > f.data.size()) {
        f.data.erase(f.data.begin(), f.data.begin() + f.head);
        f.head = 0;
    }
}

bool TrackReader::Mix(int64_t frame, int n, float* dst, const float* gains, int gainCount, int skipTrack, DWORD maxWaitMs)
{
    std::unique_lock<std::mutex> lk(m_lock);
    if (!m_thread.joinable()) return false;
    m_consumer = frame;
    auto wanted = [&](int i) { return i != skipTrack && i < gainCount && gains[i] > 0.0f; };
    bool wake = false;
    for (int i = 0; i < (int)m_want.size(); i++) {
        char w = wanted(i) ? 1 : 0;
        if (w && !m_want[i]) wake = true;
        m_want[i] = w;
    }
    if (wake) m_cvWorker.notify_all();
    m_cvWorker.notify_one();
    m_cvSink.notify_all();
    auto deadline = steady_clock::now() + milliseconds(maxWaitMs);

    while (!m_ready && !m_failed && !m_stop)
        if (m_cvData.wait_until(lk, deadline) == std::cv_status::timeout) return false;
    if (m_failed || m_stop) return false;

    const int count = std::min<int>(gainCount, (int)m_fifos.size());
    auto active = [&](int i) { return wanted(i) && m_fifos[i].ok; };

    // playback is somewhere the decoder is not (seek without a new segment, resume...): reposition it
    if (!m_seekPending) {
        const int64_t tol = m_outRate / 10;
        for (int i = 0; i < count; i++) {
            if (!active(i) || !m_fifos[i].started) continue;
            const Fifo& f = m_fifos[i];
            int64_t end = f.start + f.Frames(m_outCh);
            if (frame < f.start - tol || frame > end + m_outRate) {
                TmLog(L"track %d: playback at %lld, decoded %lld..%lld: repositioning", i, (long long)frame, (long long)f.start, (long long)end);
                SeekLocked(frame, -1);
                break;
            }
        }
    }

    for (;;) {
        bool all = true;
        for (int i = 0; i < count && all; i++) {
            if (!active(i)) continue;
            const Fifo& f = m_fifos[i];
            if (m_seekPending || (!f.eos && (!f.started || f.start + f.Frames(m_outCh) < frame + n))) all = false;
        }
        if (all || m_stop) break;
        if (m_cvData.wait_until(lk, deadline) == std::cv_status::timeout) break;
    }

    bool full = true;
    const int ch = m_outCh;
    for (int i = 0; i < count; i++) {
        if (!active(i)) continue;
        const Fifo& f = m_fifos[i];
        if (!f.started || m_seekPending) {
            if (!f.eos) full = false;
            continue;
        }
        int64_t have1 = f.start + f.Frames(ch);
        int64_t a = std::max(frame, f.start), b = std::min(frame + n, have1);
        if ((a > frame || b < frame + n) && !f.eos) full = false;
        if (b <= a) continue;
        const float g = gains[i];
        const float* src = f.data.data() + f.head + (size_t)(a - f.start) * ch;
        float* out = dst + (size_t)(a - frame) * ch;
        for (int64_t k = 0, total = (b - a) * ch; k < total; k++) out[k] += g * src[k];
    }

    int64_t keepFrom = frame - m_outRate / 5;
    if (m_backend == B_MF && !m_calibrated && !m_calRef.empty()) keepFrom = std::min(keepFrom, m_calStart - m_outRate / 10 - 16);
    for (auto& f : m_fifos) Trim(f, keepFrom);
    return full;
}

void TrackReader::BuildMatrix(Conv& c)
{
    const int ic = c.inCh, oc = m_outCh;
    c.matrix.assign((size_t)std::max(ic, 0) * oc, 0.0f);
    auto M = [&](int o, int i) -> float& { return c.matrix[(size_t)o * ic + i]; };
    if (ic <= 0) return;
    if (ic == oc) {
        for (int i = 0; i < ic; i++) M(i, i) = 1.0f;
    } else if (ic == 1) {
        for (int o = 0; o < std::min(oc, 2); o++) M(o, 0) = 1.0f;
    } else if (oc == 1) {
        for (int i = 0; i < ic; i++) M(0, i) = 1.0f / ic;
    } else if (ic == 2) {
        M(0, 0) = M(1, 1) = 1.0f;
    } else if (oc == 2) {
        DWORD mask = c.mask;
        if (!mask) {
            switch (ic) {
            case 3: mask = 0x7; break;
            case 4: mask = 0x33; break;
            case 5: mask = 0x37; break;
            case 6: mask = 0x3F; break;
            case 7: mask = 0x13F; break;
            default: mask = 0x63F; break;
            }
        }
        const float k = 0.7071f;
        int i = 0;
        for (DWORD bit = 1; bit && i < ic; bit <<= 1) {
            if (!(mask & bit)) continue;
            switch (bit) {
            case SPEAKER_FRONT_LEFT: case SPEAKER_FRONT_LEFT_OF_CENTER: M(0, i) = 1.0f; break;
            case SPEAKER_FRONT_RIGHT: case SPEAKER_FRONT_RIGHT_OF_CENTER: M(1, i) = 1.0f; break;
            case SPEAKER_FRONT_CENTER: M(0, i) = M(1, i) = k; break;
            case SPEAKER_BACK_LEFT: case SPEAKER_SIDE_LEFT: M(0, i) = k; break;
            case SPEAKER_BACK_RIGHT: case SPEAKER_SIDE_RIGHT: M(1, i) = k; break;
            case SPEAKER_BACK_CENTER: M(0, i) = M(1, i) = 0.5f; break;
            default: break; // LFE and height channels are left out of a stereo downmix
            }
            i++;
        }
    } else {
        for (int i = 0; i < std::min(ic, oc); i++) M(i, i) = 1.0f;
    }
}

// Maps channels to the output layout and resamples to the output rate.
void TrackReader::Convert(Conv& c, const float* in, int inFrames, std::vector<float>& out)
{
    const int ic = c.inCh, oc = m_outCh;
    std::vector<float> mapped((size_t)inFrames * oc);
    for (int fr = 0; fr < inFrames; fr++) {
        const float* s = in + (size_t)fr * ic;
        float* d = mapped.data() + (size_t)fr * oc;
        for (int o = 0; o < oc; o++) {
            const float* row = c.matrix.data() + (size_t)o * ic;
            float acc = 0.0f;
            for (int i = 0; i < ic; i++) acc += row[i] * s[i];
            d[o] = acc;
        }
    }
    if (c.inRate == m_outRate || c.inRate <= 0) {
        out.swap(mapped);
        return;
    }
    const double step = (double)c.inRate / m_outRate;
    out.clear();
    out.reserve((size_t)(inFrames / step + 2) * oc);
    double p = c.resLast.empty() ? 0.0 : c.resPos;
    const int n = inFrames;
    while (n > 0 && p <= n - 1) {
        int i0 = (int)std::floor(p);
        float fr = (float)(p - i0);
        const float* a = i0 < 0 ? c.resLast.data() : mapped.data() + (size_t)i0 * oc;
        const float* b = (i0 + 1 <= n - 1) ? mapped.data() + (size_t)(i0 + 1) * oc : a;
        for (int o = 0; o < oc; o++) out.push_back(a[o] + (b[o] - a[o]) * fr);
        p += step;
    }
    c.resPos = p - n;
    if (n > 0) c.resLast.assign(mapped.end() - oc, mapped.end());
}

// Puts converted audio at its timestamp; small jitter is ignored, gaps become silence. Caller holds m_lock.
void TrackReader::Append(Fifo& f, int64_t pos, const std::vector<float>& buf)
{
    const int oc = m_outCh;
    const int frames = (int)(buf.size() / oc);
    if (frames <= 0) return;
    if (!f.started) {
        f.started = true;
        f.start = pos;
        f.data.clear();
        f.head = 0;
    }
    int64_t end = f.start + f.Frames(oc);
    int64_t d = pos - end;
    const int64_t tol = m_outRate / 50;
    int skip = 0;
    if (d > tol) {
        if (d > (int64_t)m_outRate * 10) {
            f.data.clear();
            f.head = 0;
            f.start = pos;
        } else {
            f.data.insert(f.data.end(), (size_t)d * oc, 0.0f);
        }
    } else if (d < -tol) {
        skip = (int)std::min<int64_t>(-d, frames);
    }
    if (skip < frames) f.data.insert(f.data.end(), buf.begin() + (size_t)skip * oc, buf.end());
}

void TrackReader::ThreadProc()
{
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    wchar_t be[16] = L"";
    const bool forceMf = GetEnvironmentVariableW(L"TRACKMIXER_BACKEND", be, 16) && _wcsicmp(be, L"mf") == 0;
    if (forceMf || !RunLav()) RunMf();
    if (SUCCEEDED(hrCo)) CoUninitialize();
}

// ================================================================ LAV backend
static int AudioStreamIndex(IAMStreamSelect* ss, int track, int* count)
{
    DWORD n = 0;
    ss->Count(&n);
    int k = 0, idx = -1;
    for (DWORD j = 0; j < n; j++) {
        DWORD group = 0;
        if (SUCCEEDED(ss->Info((long)j, nullptr, nullptr, nullptr, &group, nullptr, nullptr, nullptr)) && group == 1) {
            if (k == track) idx = (int)j;
            k++;
        }
    }
    if (count) *count = k;
    return idx;
}

static ComPtr<IPin> FindPin(IBaseFilter* f, PIN_DIRECTION dir, const GUID* major)
{
    ComPtr<IEnumPins> e;
    if (FAILED(f->EnumPins(&e))) return nullptr;
    ComPtr<IPin> p;
    while (e->Next(1, &p, nullptr) == S_OK) {
        PIN_DIRECTION d;
        if (SUCCEEDED(p->QueryDirection(&d)) && d == dir) {
            if (!major) return p;
            ComPtr<IEnumMediaTypes> et;
            AM_MEDIA_TYPE* mt = nullptr;
            bool match = false;
            if (SUCCEEDED(p->EnumMediaTypes(&et)))
                while (!match && et->Next(1, &mt, nullptr) == S_OK) {
                    match = mt->majortype == *major;
                    DeleteMediaType(mt);
                }
            if (match) return p;
        }
        p.Reset();
    }
    return nullptr;
}

bool TrackReader::BuildLav(int i, REFERENCE_TIME startTime, unsigned gen)
{
    HRESULT hr = S_OK;
    ComPtr<IGraphBuilder> gb;
    ComPtr<IBaseFilter> src, dec, sink;
    ComPtr<IFileSourceFilter> fs;
    ComPtr<IAMStreamSelect> ss;
    ComPtr<IMediaSeeking> seek;
    ComPtr<IMediaControl> mc;
    ComPtr<IMediaFilter> mf;
    const wchar_t* step = L"graph";
    do {
        if (FAILED(hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&gb)))) break;
        step = L"splitter";
        if (FAILED(hr = CoCreateInstance(CLSID_LAVSplitterSource, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&src)))) break;
        if (FAILED(hr = gb->AddFilter(src.Get(), L"LAV Splitter Source"))) break;
        if (FAILED(hr = src.As(&fs)) || FAILED(hr = fs->Load(m_path.c_str(), nullptr))) break;
        step = L"stream select";
        if (FAILED(hr = src.As(&ss))) break;
        int idx = AudioStreamIndex(ss.Get(), i, nullptr);
        hr = E_FAIL;
        if (idx < 0) break;
        if (FAILED(hr = ss->Enable(idx, AMSTREAMSELECTENABLE_ENABLE))) break;
        step = L"decoder";
        if (FAILED(hr = CoCreateInstance(CLSID_LAVAudio, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dec)))) break;
        if (FAILED(hr = gb->AddFilter(dec.Get(), L"LAV Audio Decoder"))) break;
        sink = new CTrackSink(this, i, &hr);
        if (FAILED(hr) || FAILED(hr = gb->AddFilter(sink.Get(), L"Track Mixer sink"))) break;
        step = L"connect";
        ComPtr<IPin> aOut = FindPin(src.Get(), PINDIR_OUTPUT, &MEDIATYPE_Audio), dIn = FindPin(dec.Get(), PINDIR_INPUT, nullptr),
                     dOut = FindPin(dec.Get(), PINDIR_OUTPUT, nullptr), sIn = FindPin(sink.Get(), PINDIR_INPUT, nullptr);
        hr = E_FAIL;
        if (!aOut || !dIn || !dOut || !sIn) break;
        if (FAILED(hr = gb->ConnectDirect(aOut.Get(), dIn.Get(), nullptr))) break;
        if (FAILED(hr = gb->ConnectDirect(dOut.Get(), sIn.Get(), nullptr))) break;
        step = L"run";
        if (SUCCEEDED(gb.As(&mf))) mf->SetSyncSource(nullptr);   // no clock: decode as fast as the sink lets it
        // seek the splitter itself: the graph manager only seeks through renderers, and the sink is not one
        if (FAILED(src.As(&seek))) gb.As(&seek);
        if (FAILED(hr = gb.As(&mc))) break;
        if (seek) {
            REFERENCE_TIME t = startTime;
            seek->SetPositions(&t, AM_SEEKING_AbsolutePositioning, nullptr, AM_SEEKING_NoPositioning);
        }
        {
            std::lock_guard<std::mutex> g(m_lock);
            Lav& L = m_lav[i];
            L.graph = gb;
            L.control = mc;
            L.seeking = seek;
            L.posGen = gen;
            L.waitSeg = gen != m_seekGen;   // a seek came in while building: the worker repositions it next
            L.flushSeen = false;
            L.stopping = false;
        }
        if (FAILED(hr = mc->Run())) break;
        TmLog(L"track %d: LAV graph running from %.3f s", i, startTime / 1e7);
        return true;
    } while (false);

    TmLog(L"track %d: LAV graph failed at %s (0x%08X)", i, step, hr);
    if (mc) mc->Stop();
    std::lock_guard<std::mutex> g(m_lock);
    Lav& L = m_lav[i];
    L.graph.Reset();
    L.control.Reset();
    L.seeking.Reset();
    if (i < (int)m_fifos.size()) m_fifos[i].ok = false;
    m_cvData.notify_all();
    return false;
}

bool TrackReader::RunLav()
{
    int lavTracks = 0;
    {
        ComPtr<IBaseFilter> src;
        ComPtr<IFileSourceFilter> fs;
        ComPtr<IAMStreamSelect> ss;
        if (FAILED(CoCreateInstance(CLSID_LAVSplitterSource, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&src))) || FAILED(src.As(&fs))) {
            TmLog(L"LAV Splitter is not registered: using Media Foundation");
            return false;
        }
        if (FAILED(fs->Load(m_path.c_str(), nullptr))) {
            TmLog(L"LAV Splitter cannot open the file: using Media Foundation");
            return false;
        }
        if (SUCCEEDED(src.As(&ss))) AudioStreamIndex(ss.Get(), -1, &lavTracks);
    }
    {
        std::lock_guard<std::mutex> g(m_lock);
        m_backend = B_LAV;
        m_fifos.assign(m_trackCount, Fifo());
        for (int i = 0; i < m_trackCount; i++) m_fifos[i].ok = i < lavTracks;
        m_ready = true;
    }
    TmLog(L"LAV backend: player lists %d audio tracks, LAV %d", m_trackCount, lavTracks);
    m_cvData.notify_all();

    std::unique_lock<std::mutex> lk(m_lock);
    while (!m_stop) {
        // start the graphs playback needs
        int build = -1;
        for (int i = 0; i < m_trackCount && build < 0; i++)
            if (m_want[i] && !m_lav[i].tried && m_fifos[i].ok) build = i;
        if (build >= 0) {
            m_lav[build].tried = true;
            // right after a seek start where the player's splitter started; later, where playback is now
            const REFERENCE_TIME start = m_consumer - m_seekFrame < m_outRate ? m_seekTime
                                         : (REFERENCE_TIME)((double)m_consumer * 10000000.0 / m_outRate);
            const unsigned gen = m_seekGen;
            lk.unlock();
            BuildLav(build, start, gen);
            lk.lock();
            continue;
        }
        // reposition after seeks, one graph at a time
        m_seekPending = false;
        int need = -1;
        for (int i = 0; i < m_trackCount && need < 0; i++)
            if (m_lav[i].control && m_lav[i].posGen != m_seekGen) need = i;
        if (need >= 0) {
            Lav& L = m_lav[need];
            L.posGen = m_seekGen;
            L.waitSeg = true;
            L.flushSeen = false;
            Fifo& f = m_fifos[need];
            f.data.clear();
            f.head = 0;
            f.started = f.eos = false;
            ComPtr<IMediaSeeking> ms = L.seeking;
            const REFERENCE_TIME t = m_seekTime;
            lk.unlock();
            m_cvSink.notify_all();   // a sink waiting for room must let the flush through
            HRESULT hr = ms ? ms->SetPositions((REFERENCE_TIME*)&t, AM_SEEKING_AbsolutePositioning, nullptr, AM_SEEKING_NoPositioning) : E_NOINTERFACE;
            lk.lock();
            // SetPositions flushes and restarts the splitter before returning, so the next segment is ours
            if (L.posGen == m_seekGen) L.flushSeen = true;
            if (FAILED(hr)) TmLog(L"track %d: seek failed 0x%08X", need, hr);
            continue;
        }
        m_cvWorker.wait_for(lk, milliseconds(100));
    }
    for (auto& L : m_lav) L.stopping = true;
    lk.unlock();
    m_cvSink.notify_all();
    for (auto& L : m_lav) {
        if (L.control) L.control->Stop();
        L.seeking.Reset();
        L.control.Reset();
        L.graph.Reset();
    }
    return true;
}

bool TrackReader::SinkAccepts(const AM_MEDIA_TYPE& mt)
{
    bool f;
    int bits, ch, rate, ba;
    DWORD mask;
    return ParseWave(mt, f, bits, ch, rate, mask, ba);
}

void TrackReader::SinkFormat(int i, const AM_MEDIA_TYPE& mt)
{
    Lav& L = m_lav[i];
    Conv c;
    if (!ParseWave(mt, L.isFloat, L.bits, c.inCh, c.inRate, c.mask, L.blockAlign)) {
        L.conv.ok = false;
        return;
    }
    c.ok = true;
    BuildMatrix(c);
    L.conv = std::move(c);
    TmLog(L"track %d: LAV output %d ch %d Hz %s%d", i, L.conv.inCh, L.conv.inRate, L.isFloat ? L"float" : L"pcm", L.bits);
}

HRESULT TrackReader::SinkReceive(int i, IMediaSample* s, CTrackSinkPin* pin)
{
    Lav& L = m_lav[i];
    AM_MEDIA_TYPE* pmt = nullptr;
    if (s->GetMediaType(&pmt) == S_OK && pmt) {
        SinkFormat(i, *pmt);
        DeleteMediaType(pmt);
    }
    {
        std::lock_guard<std::mutex> g(m_lock);
        if (m_stop || L.stopping) return S_FALSE;
        if (L.waitSeg) return S_OK;
        if (L.resetConv) {
            L.resetConv = false;
            L.conv.resPos = 0.0;
            L.conv.resLast.clear();
        }
    }
    BYTE* p = nullptr;
    if (!L.conv.ok || L.blockAlign <= 0 || FAILED(s->GetPointer(&p)) || !p) return S_OK;
    const int frames = s->GetActualDataLength() / L.blockAlign;
    if (frames <= 0) return S_OK;
    REFERENCE_TIME t0 = 0, t1 = 0;
    const bool timed = SUCCEEDED(s->GetTime(&t0, &t1));
    SamplesToFloat(p, (size_t)frames * L.conv.inCh, L.isFloat, L.bits, L.tmp);
    Convert(L.conv, L.tmp.data(), frames, L.out);

    std::unique_lock<std::mutex> lk(m_lock);
    if (m_stop || L.stopping) return S_FALSE;
    if (L.waitSeg || i >= (int)m_fifos.size()) return S_OK;
    Fifo& f = m_fifos[i];
    int64_t pos = timed ? (int64_t)std::llround(((double)L.segStart + (double)t0 * L.segRate) * m_outRate / 10000000.0)
                        : (f.started ? f.start + f.Frames(m_outCh) : m_consumer);
    Append(f, pos, L.out);
    m_cvData.notify_all();
    // stay at most kLeadSeconds ahead of playback
    const int64_t lead = (int64_t)kLeadSeconds * m_outRate;
    while (!m_stop && !L.stopping && !L.waitSeg && !pin->Flushing() && f.started && f.start + f.Frames(m_outCh) > m_consumer + lead)
        m_cvSink.wait_for(lk, milliseconds(50));
    return S_OK;
}

void TrackReader::SinkNewSegment(int i, REFERENCE_TIME start, double rate)
{
    std::lock_guard<std::mutex> g(m_lock);
    Lav& L = m_lav[i];
    if (L.waitSeg) {
        if (!L.flushSeen) return;   // an old segment, from before our seek
        L.waitSeg = false;
    }
    L.segStart = start;
    L.segRate = rate > 0.0 ? rate : 1.0;
    L.resetConv = true;
}

void TrackReader::SinkBeginFlush(int i)
{
    std::lock_guard<std::mutex> g(m_lock);
    Lav& L = m_lav[i];
    if (L.waitSeg && L.posGen == m_seekGen) L.flushSeen = true;
    m_cvSink.notify_all();
}

void TrackReader::SinkEndOfStream(int i)
{
    std::lock_guard<std::mutex> g(m_lock);
    if (!m_lav[i].waitSeg && i < (int)m_fifos.size()) m_fifos[i].eos = true;
    m_cvData.notify_all();
}

// ================================================================ Media Foundation backend
void TrackReader::Feed(int64_t frame, const float* data, int n, int mainIdx)
{
    std::lock_guard<std::mutex> g(m_lock);
    if (m_backend != B_MF || m_calibrated || n <= 0) return;
    const size_t want = (size_t)(m_outRate / 6);
    if (!m_calRef.empty() && (mainIdx != m_calMain || frame != m_calStart + (int64_t)m_calRef.size())) m_calRef.clear();
    if (m_calRef.size() >= want) return;   // waiting for the worker to compare
    if (m_calRef.empty()) {
        m_calStart = frame;
        m_calMain = mainIdx;
    }
    const int ch = m_outCh;
    for (int i = 0; i < n && m_calRef.size() < want; i++) {
        float acc = 0.0f;
        for (int c = 0; c < ch; c++) acc += data[(size_t)i * ch + c];
        m_calRef.push_back(acc / ch);
    }
    if (m_calRef.size() >= want) {
        double e = 0.0;
        for (float v : m_calRef) e += (double)v * v;
        if (e / m_calRef.size() < 1e-6) m_calRef.clear();   // below -60 dBFS: nothing to compare, try the next piece
        else m_cvWorker.notify_one();
    }
}

// Worker thread, m_lock held on entry and exit. Compares the player's decode of the main track with ours
// and moves our timeline so the two line up.
bool TrackReader::TryCalibrate(std::unique_lock<std::mutex>& lk)
{
    const size_t L = (size_t)(m_outRate / 6);
    if (m_calibrated || m_calRef.size() < L) return false;
    const int maxLag = m_outRate / 10;
    if (m_calMain < 0 || m_calMain >= (int)m_fifos.size() || !m_fifos[m_calMain].ok) {
        m_calibrated = true;   // the main track is not one we can decode: nothing to compare with
        TmLog(L"calibration skipped: main track %d not decodable", m_calMain);
        return false;
    }
    const Fifo& f = m_fifos[m_calMain];
    const int64_t from = m_calStart - maxLag, to = m_calStart + (int64_t)L + maxLag;
    if (!f.started || f.start > from) {
        if (f.started) m_calRef.clear();   // that stretch is gone (or never decoded): wait for a new one
        return false;
    }
    if (f.start + f.Frames(m_outCh) < to) return false;   // not decoded yet

    std::vector<float> ref(m_calRef), mf((size_t)(to - from));
    const int ch = m_outCh;
    const float* src = f.data.data() + f.head + (size_t)(from - f.start) * ch;
    for (size_t i = 0; i < mf.size(); i++) {
        float acc = 0.0f;
        for (int c = 0; c < ch; c++) acc += src[i * ch + c];
        mf[i] = acc / ch;
    }
    const unsigned gen = m_seekGen;
    const int64_t calStart = m_calStart;
    lk.unlock();

    std::vector<double> pre(mf.size() + 1, 0.0);   // prefix sums of squares, for normalising
    for (size_t i = 0; i < mf.size(); i++) pre[i + 1] = pre[i] + (double)mf[i] * mf[i];
    double eRef = 0.0;
    for (float v : ref) eRef += (double)v * v;
    double best = -1.0;
    int bestLag = 0;
    const int n4 = (int)(L & ~(size_t)3);
    for (int lag = -maxLag; lag <= maxLag; lag++) {
        const float* m = mf.data() + (lag + maxLag);
        float a0 = 0, a1 = 0, a2 = 0, a3 = 0;
        for (int k = 0; k < n4; k += 4) {
            a0 += ref[k] * m[k];
            a1 += ref[k + 1] * m[k + 1];
            a2 += ref[k + 2] * m[k + 2];
            a3 += ref[k + 3] * m[k + 3];
        }
        double eM = pre[lag + maxLag + n4] - pre[lag + maxLag];
        double c = (a0 + a1 + a2 + a3) / (std::sqrt(eRef * eM) + 1e-12);
        if (c > best) {
            best = c;
            bestLag = lag;
        }
    }

    lk.lock();
    if (gen != m_seekGen || m_stop || m_calibrated) return false;
    if (best >= 0.6) {
        // our audio for player frame p sits at p + bestLag: move everything decoded so far, and future positions
        m_shift += bestLag;
        for (auto& ff : m_fifos)
            if (ff.started) ff.start -= bestLag;
        m_calibrated = true;
        TmLog(L"calibrated at frame %lld: offset %d frames (%.2f ms), match %.3f", (long long)calStart, bestLag,
              bestLag * 1000.0 / m_outRate, best);
    } else {
        m_calRef.clear();
        if (++m_calAttempts >= kCalMaxAttempts) {
            m_calibrated = true;
            TmLog(L"calibration gave up, best match %.3f", best);
        }
    }
    m_cvData.notify_all();
    return true;
}

static void ReadAudioFormat(IMFMediaType* t, int& ch, int& rate, DWORD& mask)
{
    UINT32 c = 0, r = 0, m = 0;
    t->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &c);
    t->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &r);
    t->GetUINT32(MF_MT_AUDIO_CHANNEL_MASK, &m);
    ch = (int)c;
    rate = (int)r;
    mask = m;
}

void TrackReader::RunMf()
{
    bool mfUp = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));

    ComPtr<IMFMediaSource> source;
    ComPtr<IMFSourceReader> reader;
    std::vector<DWORD> mfIndex;   // MF stream index of each audio track, in file order
    std::vector<Conv> conv;

    if (mfUp) {
        ComPtr<IMFSourceResolver> res;
        ComPtr<IUnknown> unk;
        MF_OBJECT_TYPE ot = MF_OBJECT_INVALID;
        if (SUCCEEDED(MFCreateSourceResolver(&res)) &&
            SUCCEEDED(res->CreateObjectFromURL(m_path.c_str(), MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_READ, nullptr, &ot, &unk)))
            unk.As(&source);
        std::vector<DWORD> audio;
        ComPtr<IMFPresentationDescriptor> pd;
        if (source && SUCCEEDED(source->CreatePresentationDescriptor(&pd))) {
            DWORD n = 0;
            pd->GetStreamDescriptorCount(&n);
            for (DWORD i = 0; i < n; i++) {
                BOOL sel = FALSE;
                ComPtr<IMFStreamDescriptor> sd;
                ComPtr<IMFMediaTypeHandler> h;
                GUID major = GUID_NULL;
                if (FAILED(pd->GetStreamDescriptorByIndex(i, &sel, &sd))) continue;
                if (SUCCEEDED(sd->GetMediaTypeHandler(&h))) h->GetMajorType(&major);
                if (major == MFMediaType_Audio) audio.push_back(i);
            }
        }
        // Windows' MPEG-4 source lists the tracks of a file in reverse order (seen on Windows 11);
        // the player lists them in file order.
        const wchar_t* ext = PathFindExtensionW(m_path.c_str());
        for (const wchar_t* e : { L".mp4", L".m4v", L".m4a", L".mov", L".3gp", L".3g2" })
            if (_wcsicmp(ext, e) == 0) std::reverse(audio.begin(), audio.end());
        ComPtr<IMFAttributes> attr;
        MFCreateAttributes(&attr, 1);
        if (source && !audio.empty() && SUCCEEDED(MFCreateSourceReaderFromMediaSource(source.Get(), attr.Get(), &reader))) {
            reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
            for (DWORD i : audio) {
                Conv c;
                ComPtr<IMFMediaType> want;
                MFCreateMediaType(&want);
                want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
                if (SUCCEEDED(reader->SetStreamSelection(i, TRUE)) && SUCCEEDED(reader->SetCurrentMediaType(i, nullptr, want.Get()))) {
                    ComPtr<IMFMediaType> cur;
                    if (SUCCEEDED(reader->GetCurrentMediaType(i, &cur))) {
                        ReadAudioFormat(cur.Get(), c.inCh, c.inRate, c.mask);
                        c.ok = c.inCh > 0 && c.inRate > 0;
                    }
                }
                if (c.ok) BuildMatrix(c);
                else reader->SetStreamSelection(i, FALSE);
                TmLog(L"track %d: MF stream %lu %s, %d ch, %d Hz", (int)conv.size(), i, c.ok ? L"ok" : L"cannot decode", c.inCh, c.inRate);
                mfIndex.push_back(i);
                conv.push_back(std::move(c));
            }
        }
        if (!reader) TmLog(L"Media Foundation cannot open %s", m_path.c_str());
    }

    {
        std::lock_guard<std::mutex> g(m_lock);
        m_backend = B_MF;
        bool anyOk = false;
        for (auto& c : conv) anyOk |= c.ok;
        if (!reader || !anyOk) {
            m_failed = true;
        } else {
            m_fifos.assign(conv.size(), Fifo());
            for (size_t k = 0; k < conv.size(); k++) m_fifos[k].ok = conv[k].ok;
            m_ready = true;
        }
    }
    m_cvData.notify_all();

    std::vector<float> chunk, converted;
    while (reader) {
        int64_t seekTo = -1, shift = 0;
        unsigned gen = 0;
        {
            std::unique_lock<std::mutex> lk(m_lock);
            if (m_stop || m_failed) break;
            if (TryCalibrate(lk)) continue;
            if (m_stop) break;
            if (m_seekPending) {
                seekTo = m_seekFrame;
                m_seekPending = false;
            }
            gen = m_seekGen;
            shift = m_shift;
            if (seekTo < 0) {
                bool need = false;
                for (auto& f : m_fifos) {
                    if (!f.ok || f.eos) continue;
                    if (!f.started || f.start + f.Frames(m_outCh) < m_consumer + (int64_t)kLeadSeconds * m_outRate) need = true;
                }
                if (!need) {
                    m_cvWorker.wait_for(lk, milliseconds(100));
                    continue;
                }
            }
        }

        if (seekTo >= 0) {
            for (auto& c : conv) {
                c.resPos = 0.0;
                c.resLast.clear();
            }
            // start a little early so the first decoded samples cover the target
            LONGLONG ts = (LONGLONG)((double)(seekTo + shift) * 10000000.0 / m_outRate) - 1000000;
            PROPVARIANT pv;
            PropVariantInit(&pv);
            pv.vt = VT_I8;
            pv.hVal.QuadPart = ts < 0 ? 0 : ts;
            reader->SetCurrentPosition(GUID_NULL, pv);
            PropVariantClear(&pv);
            continue;
        }

        DWORD streamIdx = 0, flags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> sample;
        HRESULT hr = reader->ReadSample((DWORD)MF_SOURCE_READER_ANY_STREAM, 0, &streamIdx, &flags, &ts, &sample);
        int ti = -1;
        for (size_t k = 0; k < mfIndex.size(); k++)
            if (mfIndex[k] == streamIdx) ti = (int)k;

        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR)) {
            TmLog(L"ReadSample failed 0x%08X", hr);
            std::lock_guard<std::mutex> g(m_lock);
            for (auto& f : m_fifos) f.eos = true;
            m_cvData.notify_all();
            continue;
        }
        if (ti >= 0 && (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)) {
            ComPtr<IMFMediaType> cur;
            if (SUCCEEDED(reader->GetCurrentMediaType(streamIdx, &cur))) {
                Conv& c = conv[ti];
                int ch = 0, rate = 0;
                DWORD mask = 0;
                ReadAudioFormat(cur.Get(), ch, rate, mask);
                if (ch && rate) {
                    c.inCh = ch;
                    c.inRate = rate;
                    c.mask = mask;
                    c.resLast.clear();
                    BuildMatrix(c);
                }
            }
        }

        converted.clear();
        if (sample && ti >= 0 && conv[ti].ok) {
            ComPtr<IMFMediaBuffer> buf;
            if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf))) {
                BYTE* p = nullptr;
                DWORD maxLen = 0, curLen = 0;
                if (SUCCEEDED(buf->Lock(&p, &maxLen, &curLen))) {
                    int frames = (int)(curLen / (sizeof(float) * conv[ti].inCh));
                    chunk.assign((const float*)p, (const float*)p + (size_t)frames * conv[ti].inCh);
                    buf->Unlock();
                    Convert(conv[ti], chunk.data(), frames, converted);
                }
            }
        }

        std::lock_guard<std::mutex> g(m_lock);
        if (gen != m_seekGen || m_stop) continue; // a seek came in meanwhile: drop this chunk
        if (ti >= 0) {
            if (!converted.empty())
                Append(m_fifos[ti], (int64_t)std::llround((double)ts * m_outRate / 10000000.0) - m_shift, converted);
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) m_fifos[ti].eos = true;
        } else if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            for (auto& f : m_fifos) f.eos = true;
        }
        m_cvData.notify_all();
    }

    reader.Reset();
    if (source) source->Shutdown();
    source.Reset();
    if (mfUp) MFShutdown();
}
