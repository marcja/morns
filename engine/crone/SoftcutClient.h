//
// Created by emb on 11/28/18.
//
// morns (ticket #120): copied from norns v2.9.4 crone/src/SoftcutClient.h.
// Changes are marked "morns:": no JACK Client<2, 2> base; the audio loop
// (engine/rt/mixer_process.cpp) fills `source` and `sink` and calls process()
// once per block. The sample rate is fixed at 48 kHz (ADR 0005) and set by
// the constructor. Buffers stay in memory only (ADR 0014).

#ifndef CRONE_CUTCLIENT_H
#define CRONE_CUTCLIENT_H

#include <iostream>

#include "BufDiskWorker.h"
#include "Bus.h"
#include "Commands.h"
#include "Utilities.h"
#include "softcut/Softcut.h"
#include "softcut/Types.h"

namespace crone {
class SoftcutClient {
  public:
    static constexpr float MaxRate = static_cast<float>(softcut::Resampler::OUT_BUF_FRAMES);
    static constexpr float MinRate = static_cast<float>(softcut::Resampler::OUT_BUF_FRAMES * -1);
    enum { MaxBlockFrames = 2048 };
    enum { BufFrames = 16777216 };
    enum { NumVoices = 6 };
    enum { NumBuffers = 2 };
    typedef enum { SourceAdc = 0 } SourceId;
    typedef Bus<2, MaxBlockFrames> StereoBus;
    typedef Bus<1, MaxBlockFrames> MonoBus;

  public:
    SoftcutClient();

    // morns: the JACK client's port buffers, set by the caller before
    // process(): one stereo source (the mixer's cut sink) and one stereo sink
    // (the mixer's cut source).
    typedef const float* Source[2];
    typedef float* Sink[2];
    Source source[1];
    Sink sink[1];

    // morns: public (upstream: called from the JACK process callback).
    void process(size_t numFrames);

    // morns: both buffers as one block, for prefaulting and wiring them
    // (crone_softcut_init).
    static constexpr size_t BufBytes = sizeof(float) * NumBuffers * BufFrames;
    float* bufData() { return &buf[0][0]; }

  private:
    // processors
    softcut::Softcut<NumVoices> cut;
    // main buffer
    float buf[NumBuffers][BufFrames];
    // buffer index for use with BufDiskWorker
    int bufIdx[NumBuffers];
    // busses
    StereoBus mix;
    MonoBus input[NumVoices];
    MonoBus output[NumVoices];
    // levels
    LogRamp inLevel[2][NumVoices];
    LogRamp outLevel[NumVoices];
    LogRamp outPan[NumVoices];
    LogRamp fbLevel[NumVoices][NumVoices];
    // enabled flags
    bool enabled[NumVoices];
    softcut::phase_t quantPhase[NumVoices];
    float bufDur;

  private:
    void setSampleRate(unsigned int sr);
    inline size_t secToFrame(float sec) {
        // morns: 48 kHz (upstream: jack_get_sample_rate).
        return static_cast<size_t>(sec * 48000.f);
    }

  public:
    // called from audio thread
    void handleCommand(Commands::CommandPacket* p);

    // these accessors can be called from other threads, so don't need to go through the commands
    // queue
    //-- buffer manipulation
    //-- time parameters are in seconds
    //-- negative 'dur' parameter reads/clears/writes as much as possible.
    void readBufferMono(const std::string& path, float startTimeSrc = 0.f, float startTimeDst = 0.f,
                        float dur = -1.f, int chanSrc = 0, int chanDst = 0, float preserve = 0.f,
                        float mix = 1.f) {
        BufDiskWorker::requestReadMono(bufIdx[chanDst], path, startTimeSrc, startTimeDst, dur,
                                       chanSrc, preserve, mix);
    }

    void readBufferStereo(const std::string& path, float startTimeSrc = 0.f,
                          float startTimeDst = 0.f, float dur = -1.f, float preserve = 0.f,
                          float mix = 1.f) {
        BufDiskWorker::requestReadStereo(bufIdx[0], bufIdx[1], path, startTimeSrc, startTimeDst,
                                         dur, preserve, mix);
    }

    void writeBufferMono(const std::string& path, float start, float dur, int chan) {
        BufDiskWorker::requestWriteMono(bufIdx[chan], path, start, dur);
    }

    void writeBufferStereo(const std::string& path, float start, float dur) {
        BufDiskWorker::requestWriteStereo(bufIdx[0], bufIdx[1], path, start, dur);
    }

    void clearBuffer(int chan, float start = 0.f, float dur = -1) {
        if (chan < 0 || chan > 1) {
            return;
        }
        BufDiskWorker::requestClear(bufIdx[chan], start, dur);
    }

    void clearBufferWithFade(int chan, float start = 0.f, float dur = -1, float fadeTime = 0.f,
                             float preserve = 0.f) {
        if (chan < 0 || chan > 1) {
            return;
        }
        BufDiskWorker::requestClearWithFade(bufIdx[chan], start, dur, fadeTime, preserve);
    }

    void copyBuffer(int srcChan, int dstChan, float srcStart = 0.f, float dstStart = 0.f,
                    float dur = -1, float fadeTime = 0.f, float preserve = 0.f,
                    bool reverse = false) {
        if (srcChan < 0 || srcChan > 1 || dstChan < 0 || dstChan > 1) {
            return;
        }
        BufDiskWorker::requestCopy(bufIdx[srcChan], bufIdx[dstChan], srcStart, dstStart, dur,
                                   fadeTime, preserve, reverse);
    }

    void renderSamples(int chan, float start, float dur, int count,
                       BufDiskWorker::RenderCallback callback) {
        if (chan < 0 || chan > 1 || count < 1) {
            return;
        }
        BufDiskWorker::requestRender(bufIdx[chan], start, dur, count, callback);
    }

    // check if quantized phase has changed for a given voice
    bool checkVoiceQuantPhase(int i) {
        if (quantPhase[i] != cut.getQuantPhase(i)) {
            quantPhase[i] = cut.getQuantPhase(i);
            return true;
        } else {
            return false;
        }
    }

    softcut::phase_t getQuantPhase(int i) { return cut.getQuantPhase(i); }

    void setPhaseQuant(int i, softcut::phase_t q) { cut.setPhaseQuant(i, q); }

    void setPhaseOffset(int i, float sec) { cut.setPhaseOffset(i, sec); }

    int getNumVoices() const { return NumVoices; }

    float getPosition(int i) { return cut.getSavedPosition(i); }

    void reset();

  private:
    void clearBusses(size_t numFrames);
    void mixInput(size_t numFrames);
    void mixOutput(size_t numFrames);
};
} // namespace crone

#endif // CRONE_CUTCLIENT_H
