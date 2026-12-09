// MPC Track Mixer - decodes the other audio tracks of the playing file, ahead of playback.
// Copyright (c) 2026 MPC Track Mixer contributors. MIT License.
//
// Preferred backend: LAV Splitter + LAV Audio Decoder in a private, clock-less DirectShow graph per track.
// Same decoders as the player, so track order and timing match the player's exactly.
// Fallback when LAV is not registered: Media Foundation, lined up with the player by cross-correlation.
#pragma once
#include "Common.h"
#include <condition_variable>
#include <thread>

class CTrackSinkPin;

class TrackReader {
public:
    TrackReader() = default;
    ~TrackReader() { Stop(); }

    // Starts decoding on a worker thread; output is float, interleaved, outCh channels at outRate.
    // trackCount = audio tracks the player's splitter lists.
    void Start(const std::wstring& path, int outRate, int outCh, int trackCount);
    void Stop();
    bool Matches(const std::wstring& path, int outRate, int outCh) const;

    // Next reads start at this frame (output rate). Drops everything decoded so far.
    // exact: the position the player's splitter was asked to seek to, if known (-1 = use frame).
    void Seek(int64_t frame, REFERENCE_TIME exact = -1);

    // Media Foundation backend only: the player's own decode of track mainIdx, used once per file to line
    // Media Foundation's timestamps up with the player's (decoders trim AAC priming differently, ~21 ms).
    void Feed(int64_t frame, const float* data, int n, int mainIdx);
    bool NeedsCalibration() const;

    // Adds gains[t] * track t into dst for frames [frame, frame + n), for every track with a gain > 0
    // except skipTrack. Waits up to maxWaitMs for the decoder to catch up; returns false if something was missing.
    bool Mix(int64_t frame, int n, float* dst, const float* gains, int gainCount, int skipTrack, DWORD maxWaitMs);

private:
    friend class CTrackSinkPin;
    enum Backend { B_NONE, B_LAV, B_MF };

    // channel mapping and resampling state of one track (used by one thread only)
    struct Conv {
        bool ok = false;
        int inCh = 0, inRate = 0;
        DWORD mask = 0;
        std::vector<float> matrix;      // outCh x inCh
        double resPos = 0.0;            // linear resampler state (inRate != outRate)
        std::vector<float> resLast;
    };
    // decoded audio waiting for playback, guarded by m_lock
    struct Fifo {
        bool ok = false;
        bool eos = false;
        bool started = false;
        std::vector<float> data;
        size_t head = 0;                // in floats
        int64_t start = 0;              // frame index (output rate) of data[head]
        int64_t Frames(int ch) const { return (int64_t)((data.size() - head) / ch); }
    };
    // one private LAV graph
    struct Lav {
        ComPtr<IGraphBuilder> graph;    // worker thread only
        ComPtr<IMediaControl> control;
        ComPtr<IMediaSeeking> seeking;
        bool tried = false;
        // shared with the sink, under m_lock
        bool waitSeg = false;           // drop samples until the NewSegment that follows our seek
        bool flushSeen = false;
        bool stopping = false;
        bool resetConv = false;
        unsigned posGen = 0;            // seek generation this graph is positioned for
        REFERENCE_TIME segStart = 0;
        double segRate = 1.0;
        // sink thread only
        Conv conv;
        bool isFloat = false;
        int bits = 0, blockAlign = 0;
        std::vector<float> tmp, out;
    };

    void ThreadProc();
    bool RunLav();
    void RunMf();
    bool BuildLav(int track, REFERENCE_TIME startTime, unsigned gen);
    void BuildMatrix(Conv& c);
    void Convert(Conv& c, const float* in, int inFrames, std::vector<float>& out);
    void Append(Fifo& f, int64_t pos, const std::vector<float>& buf);
    void Trim(Fifo& f, int64_t keepFrom);
    void SeekLocked(int64_t frame, REFERENCE_TIME exact);
    bool TryCalibrate(std::unique_lock<std::mutex>& lk);

    // called by the sinks of the private graphs, on their streaming threads
    static bool SinkAccepts(const AM_MEDIA_TYPE& mt);
    void SinkFormat(int track, const AM_MEDIA_TYPE& mt);
    HRESULT SinkReceive(int track, IMediaSample* s, CTrackSinkPin* pin);
    void SinkNewSegment(int track, REFERENCE_TIME start, double rate);
    void SinkBeginFlush(int track);
    void SinkEndOfStream(int track);

    std::wstring m_path;
    int m_outRate = 48000, m_outCh = 2, m_trackCount = 0;

    std::thread m_thread;
    mutable std::mutex m_lock;
    std::condition_variable m_cvWorker, m_cvData, m_cvSink;
    Backend m_backend = B_NONE;
    bool m_stop = false;
    bool m_ready = false, m_failed = false;
    bool m_seekPending = false;
    int64_t m_seekFrame = 0;
    REFERENCE_TIME m_seekTime = 0;
    unsigned m_seekGen = 0;
    int64_t m_consumer = 0;
    std::vector<Fifo> m_fifos;
    std::vector<Lav> m_lav;
    std::vector<char> m_want;           // tracks Mix currently needs

    // Media Foundation timestamp alignment (see Feed)
    bool m_calibrated = false;
    int m_calAttempts = 0;
    int64_t m_shift = 0;                // MF position - player position for the same audio
    int m_calMain = -1;
    int64_t m_calStart = 0;
    std::vector<float> m_calRef;        // player's decode, mono
};
