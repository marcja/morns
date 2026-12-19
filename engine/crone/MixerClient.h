//
// Created by emb on 11/28/18.
//
// morns (ticket #119): copied from norns v2.9.4 crone/src/MixerClient.h.
// Changes: no JACK Client<6, 6> base; the audio loop (engine/rt/mixer_process.cpp)
// fills `source` and `sink` and calls process() once per block. No Tape: tape
// is out of scope (the tape bus stays silent; tape levels are still kept).
// The sample rate is fixed at 48 kHz (ADR 0005) and set by the constructor.

#ifndef CRONE_MIXERCLIENT_H
#define CRONE_MIXERCLIENT_H

#include <atomic>

#include "Bus.h"
#include "Commands.h"
#include "PeakMeter.h"
#include "Utilities.h"
#include <cmath>

#include "effects/StereoCompressor.h"
#include "effects/ZitaReverb.h"

namespace crone {
class MixerClient {

  public:
    enum { MaxBufFrames = 2048 };
    typedef enum { SourceAdc = 0, SourceCut = 1, SourceExt = 2 } SourceId;
    typedef enum { SinkDac = 0, SinkCut = 1, SinkExt = 2 } SinkId;
    typedef Bus<2, MaxBufFrames> StereoBus;

  public:
    MixerClient();
    /// FIXME: the "commands" structure shouldn't really be necessary.
    /// should be able to refactor most/all parameters for atomic access.
    // called from audio thread
    void handleCommand(Commands::CommandPacket* p);

    // morns: the JACK client's port buffers, set by the caller before
    // process(): stereo pairs indexed by SourceId and SinkId.
    typedef const float* Source[2];
    typedef float* Sink[2];
    Source source[3];
    Sink sink[3];

    // morns: public (upstream: called from the JACK process callback).
    void process(size_t numFrames);

  private:
    void setSampleRate(unsigned int sr);

  private:
    void processFx(size_t numFrames);
    void setFxDefaults();

  private:
    // processors
    StereoCompressor comp;
    ZitaReverb reverb;

    // busses
    struct BusList {
        // sources
        StereoBus adc_source;
        StereoBus cut_source;
        StereoBus ext_source;
        // sinks
        StereoBus ext_sink;
        StereoBus cut_sink;
        StereoBus dac_sink;
        // fx I/O
        StereoBus ins_in;
        StereoBus ins_out;
        StereoBus aux_in;
        StereoBus aux_out;
        // monitor mix
        StereoBus adc_monitor;
        // tape playback
        StereoBus tape;
        BusList();
    };
    BusList bus;

    // levels
    struct SmoothLevelList {
      public:
        // "master" I/O levels
        LogRamp adc;
        LogRamp dac;
        LogRamp ext;
        LogRamp cut;
        LogRamp monitor;
        LogRamp tape;
        // softcut input levels
        LogRamp adc_cut;
        LogRamp ext_cut;
        LogRamp tape_cut;
        // aux send levels
        LogRamp monitor_aux;
        LogRamp cut_aux;
        LogRamp ext_aux;
        LogRamp tape_aux;
        // FX return / mix levels
        LogRamp aux;
        LogRamp ins_mix;

        SmoothLevelList();
        void setSampleRate(float sr);
    };

    SmoothLevelList smoothLevels;

    struct StaticLevelList {
        // 2x2 matrix for monitor mix
        float monitor_mix[4];
        StaticLevelList();
    };
    StaticLevelList staticLevels;

    // other state
    struct EnabledList {
        bool reverb;
        bool comp;
        EnabledList();
    };
    EnabledList enabled;

    PeakMeter inPeak[2];
    PeakMeter outPeak[2];

  public:
    float getInputPeakPos(int ch) { return inPeak[ch].getPos(); }

    float getOutputPeakPos(int ch) { return outPeak[ch].getPos(); }

    // morns (#121): the linear peaks, for the amp_* system polls.
    float getInputPeak(int ch) { return inPeak[ch].get(); }
    float getOutputPeak(int ch) { return outPeak[ch].get(); }
};
} // namespace crone

#endif // CRONE_MIXERCLIENT_H
