#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

constexpr int kNumDecks = 4;

//==============================================================================
// A saved station or podcast (or, for episodes, a title + audio URL).
struct Entry
{
    juce::String name;
    juce::String url;
};

//==============================================================================
// Saved stations and podcasts, stored in ~/.config/NetRadio/library.json so
// they are shared by every project and every instance of the plugin.
class Library
{
public:
    Library() { load(); }

    void load();
    void save() const;

    juce::Array<Entry> stations;
    juce::Array<Entry> podcasts;

    static juce::File getFile();
};

//==============================================================================
// Downloads a podcast RSS feed (using curl) and extracts the episodes.
class FeedFetcher : public juce::Thread
{
public:
    // Called on the fetch thread. Hop to the message thread inside the callback.
    using Callback = std::function<void (juce::Array<Entry> episodes, juce::String error)>;

    FeedFetcher() : juce::Thread ("NetRadio feed fetcher") {}
    ~FeedFetcher() override { cancel(); }

    void fetch (const juce::String& feedUrl, Callback onDone);
    void cancel();

    void run() override;

private:
    juce::String url;
    Callback callback;
    juce::CriticalSection procLock;
    std::unique_ptr<juce::ChildProcess> proc;
};

//==============================================================================
// Single-producer / single-consumer ring buffer of stereo frames.
// Positions are counted in frames since the last reset().
class FrameRing
{
public:
    // Not thread-safe: only call while neither the producer nor the consumer is active.
    void setCapacity (int frames)
    {
        if (frames != cap)
        {
            data.assign ((size_t) frames * 2, 0.0f);
            cap = frames;
        }

        writePos.store (0);
        readPos.store (0);
    }

    int getCapacity() const { return cap; }

    // consumer side
    juce::int64 readable() const
    {
        return writePos.load (std::memory_order_acquire) - readPos.load (std::memory_order_relaxed);
    }

    void frameAt (juce::int64 offsetFromRead, float& l, float& r) const
    {
        const size_t idx = (size_t) ((readPos.load (std::memory_order_relaxed) + offsetFromRead) % cap) * 2;
        l = data[idx];
        r = data[idx + 1];
    }

    void advance (juce::int64 frames)
    {
        readPos.store (readPos.load (std::memory_order_relaxed) + frames, std::memory_order_release);
    }

    juce::int64 getReadPos() const { return readPos.load (std::memory_order_acquire); }

    // producer side
    juce::int64 writable() const
    {
        return (juce::int64) cap - (writePos.load (std::memory_order_relaxed) - readPos.load (std::memory_order_acquire));
    }

    void write (const float* interleavedStereo, int frames)
    {
        const juce::int64 w = writePos.load (std::memory_order_relaxed);

        for (int i = 0; i < frames; ++i)
        {
            const size_t idx = (size_t) ((w + i) % cap) * 2;
            data[idx]     = interleavedStereo[(size_t) i * 2];
            data[idx + 1] = interleavedStereo[(size_t) i * 2 + 1];
        }

        writePos.store (w + frames, std::memory_order_release);
    }

private:
    std::vector<float> data = std::vector<float> (2, 0.0f);
    int cap = 1;
    std::atomic<juce::int64> writePos { 0 };
    std::atomic<juce::int64> readPos { 0 };
};

//==============================================================================
// Runs ffmpeg as a child process, decodes the source (stream URL or local file)
// to 32-bit float stereo at the host sample rate and pushes it into a FrameRing.
class StreamReader : public juce::Thread
{
public:
    enum State { Stopped = 0, Connecting, Receiving, Retrying, Failed, Finished };

    explicit StreamReader (FrameRing& ringToFill);
    ~StreamReader() override;

    // live = true: live radio (reconnects when the stream ends).
    // live = false: file or podcast episode (plays once; can start at an offset
    // and be time-stretched with 'tempo' while keeping the pitch).
    void begin (const juce::String& source, bool live, double hostSampleRate,
                double startSeconds, double tempo);
    void stop();
    int getState() const { return state.load(); }

    void run() override;

private:
    void push (const float* interleavedStereo, int numFrames);

    FrameRing& ring;
    juce::String sourceToPlay;
    bool isLive = true;
    double sampleRate = 44100.0;
    double startAt = 0.0;
    double atempo = 1.0;
    std::atomic<int> state { Stopped };

    juce::CriticalSection procLock;
    std::unique_ptr<juce::ChildProcess> proc;
};

//==============================================================================
// One independent player: its own source, buffer, reader and playback state.
class Deck
{
public:
    Deck() = default;
    ~Deck();

    // message thread
    void prepare (double sampleRate);
    void start (const juce::String& source, const juce::String& title, bool isLive,
                double startSeconds, double tempo);
    void stop();
    void updateTempo (bool keepPitch, double speed);   // called ~4x per second

    // audio thread: adds this deck's audio into left/right
    void mix (float* left, float* right, int numSamples, float targetGain,
              double speed, bool keepPitch);

    bool isWanted() const { return wantPlay.load(); }
    bool isPrimed() const { return primed.load(); }
    bool isLive() const { return live.load(); }
    int getReaderState() const { return reader.getState(); }
    juce::String getSource() const;
    juce::String getTitle() const;
    double getPositionSeconds() const;

private:
    void restartAt (double startSeconds, double tempo, bool shouldPlay);   // 'control' held
    double positionLocked() const;

    mutable juce::CriticalSection control;   // serialises control calls
    juce::SpinLock audioLock;                // guards ring resets against the audio thread

    FrameRing ring;
    StreamReader reader { ring };

    juce::String source, title;
    std::atomic<bool> live { true };
    std::atomic<bool> wantPlay { false };
    std::atomic<bool> primed { false };
    std::atomic<int> prebuffer { 44100 };

    double sampleRate = 0.0;
    double startOffset = 0.0;    // source position (seconds) where ffmpeg started
    double runTempo = 1.0;       // atempo value the running ffmpeg was started with
    double pendingTempo = 1.0;
    int pendingTicks = 0;

    double phase = 0.0;          // audio thread only
    float lastGain = 1.0f;       // audio thread only
};

//==============================================================================
class NetRadioProcessor : public juce::AudioProcessor,
                          private juce::Timer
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
    void startDeck (int index, const juce::String& source, const juce::String& title, bool live);
    void stopDeck (int index);
    Deck& getDeck (int index) { return decks[(size_t) index]; }

    juce::AudioProcessorValueTreeState apvts;
    Library library;   // message thread only

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void timerCallback() override;

    std::array<Deck, kNumDecks> decks;

    std::atomic<float>* volumeParam[kNumDecks] {};
    std::atomic<float>* speedParam[kNumDecks] {};
    std::atomic<float>* muteParam[kNumDecks] {};
    std::atomic<float>* keepParam[kNumDecks] {};
    std::atomic<float>* masterParam = nullptr;
    float lastMaster = 1.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NetRadioProcessor)
};
