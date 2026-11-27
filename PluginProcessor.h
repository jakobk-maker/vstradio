#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <memory>
#include <vector>

//==============================================================================
// Runs ffmpeg as a child process, decodes the stream to 32-bit float stereo at
// the host sample rate and pushes the frames into a lock-free FIFO.
class StreamReader : public juce::Thread
{
public:
    enum State { Stopped = 0, Connecting, Receiving, Retrying, Failed };

    StreamReader (juce::AbstractFifo& fifoToFill, std::vector<float>& storageToFill);
    ~StreamReader() override;

    void begin (const juce::String& streamUrl, double hostSampleRate);
    void stop();
    int getState() const { return state.load(); }

    void run() override;

private:
    void push (const float* interleavedStereo, int numFrames);

    juce::AbstractFifo& fifo;
    std::vector<float>& storage;
    juce::String url;
    double sampleRate = 44100.0;
    std::atomic<int> state { Stopped };

    juce::CriticalSection procLock;
    std::unique_ptr<juce::ChildProcess> proc;
};

//==============================================================================
class NetRadioProcessor : public juce::AudioProcessor
{
public:
    NetRadioProcessor();
    ~NetRadioProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "NetRadio"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // Called from the editor / message thread
    void startStream (const juce::String& url);
    void stopStream();
    bool isWanted() const { return wantPlay.load(); }
    bool isPrimed() const { return primed.load(); }
    int getReaderState() const { return reader.getState(); }
    juce::String getUrl() const;

    juce::AudioProcessorValueTreeState apvts;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void restartLocked();   // call with 'control' held

    juce::CriticalSection control;      // serialises control calls (message thread)
    juce::SpinLock audioLock;           // guards FIFO reset against the audio thread

    juce::AbstractFifo fifo { 1 };
    std::vector<float> storage;
    StreamReader reader { fifo, storage };

    juce::String currentUrl;
    double currentSampleRate = 0.0;

    std::atomic<bool> wantPlay { false };
    std::atomic<bool> primed { false };
    std::atomic<int> prebufferFrames { 44100 };
    std::atomic<float>* volumeDb = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NetRadioProcessor)
};
