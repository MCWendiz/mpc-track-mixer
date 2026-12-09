// MPC Track Mixer - the DirectShow filter.
// Copyright (c) 2026 MPC Track Mixer contributors. MIT License.
#pragma once
#include "Common.h"
#include "State.h"
#include "TrackReader.h"

// In-place audio filter placed after the audio decoder. The decoder delivers the track the splitter
// has selected; the other tracks of the same file are decoded here and added on top.
class CTrackMixer : public CTransInPlaceFilter, public IAMStreamSelect {
public:
    static CUnknown* WINAPI CreateInstance(LPUNKNOWN pUnk, HRESULT* phr);
    DECLARE_IUNKNOWN
    STDMETHODIMP NonDelegatingQueryInterface(REFIID riid, void** ppv) override;

    // CTransInPlaceFilter
    HRESULT CheckInputType(const CMediaType* mt) override;
    HRESULT Transform(IMediaSample* pSample) override;
    HRESULT SetMediaType(PIN_DIRECTION dir, const CMediaType* mt) override;
    HRESULT StartStreaming() override;
    HRESULT StopStreaming() override;
    HRESULT NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate) override;
    HRESULT EndFlush() override;
    STDMETHODIMP JoinFilterGraph(IFilterGraph* pGraph, LPCWSTR pName) override;

    // IAMStreamSelect: the entries show up in MPC-HC under Play > Filters > Track Mixer
    STDMETHODIMP Count(DWORD* pcStreams) override;
    STDMETHODIMP Info(long lIndex, AM_MEDIA_TYPE** ppmt, DWORD* pdwFlags, LCID* plcid, DWORD* pdwGroup,
                      WCHAR** ppszName, IUnknown** ppObject, IUnknown** ppUnk) override;
    STDMETHODIMP Enable(long lIndex, DWORD dwFlags) override;

private:
    CTrackMixer(LPUNKNOWN pUnk, HRESULT* phr);
    ~CTrackMixer() override;

    struct Format {
        bool ok = false;
        bool isFloat = false;
        int bits = 0;        // container bits per sample: 16, 24, 32
        int channels = 0;
        int rate = 0;
        int blockAlign = 0;
    };
    static bool ParseFormat(const AM_MEDIA_TYPE& mt, Format& f);

    std::shared_ptr<Session> EnsureSession();   // finds the file and its tracks in the graph
    void ToFloat(const BYTE* p, int frames, float gain);
    void FromFloat(BYTE* p, int frames);

    std::mutex m_sesLock;
    std::shared_ptr<Session> m_session;
    TrackReader m_reader;
    Format m_fmt;
    std::vector<float> m_mix;

    REFERENCE_TIME m_segStart = 0;
    double m_segRate = 1.0;
    int64_t m_nextFrame = 0;
    bool m_needSeek = true;
    int m_warmup = 0;            // buffers after a (re)start/seek that may wait longer for the decoder
};
