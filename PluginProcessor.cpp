#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <cstring>

//==============================================================================
// StreamReader
//==============================================================================
StreamReader::StreamReader (juce::AbstractFifo& fifoToFill, std::vector<float>& storageToFill)
    : juce::Thread ("NetRadio reader"), fifo (fifoToFill), storage (storageToFill)
{
}

StreamReader::~StreamReader()
{
    stop();
}

void StreamReader::begin (const juce::String& streamUrl, double hostSampleRate)
{
    jassert (! isThreadRunning());
    url = streamUrl;
    sampleRate = hostSampleRate;
    state = Connecting;
    startThread();
}

void StreamReader::stop()
{
    signalThreadShouldExit();
    {
        const juce::ScopedLock sl (procLock);
        if (proc != nullptr)
            proc->kill();
    }
    stopThread (4000);
    state = Stopped;
}

void StreamReader::push (const float* data, int numFrames)
{
    int done = 0;

    while (done < numFrames && ! threadShouldExit())
    {
        int s1 = 0, n1 = 0, s2 = 0, n2 = 0;
        fifo.prepareToWrite (numFrames - done, s1, n1, s2, n2);

        if (n1 + n2 == 0)
        {
            wait (10);   // buffer full: wait for the audio thread to drain it
            continue;
        }

        if (n1 > 0)
            std::memcpy (&storage[(size_t) s1 * 2], data + (size_t) done * 2, sizeof (float) * 2 * (size_t) n1);
        if (n2 > 0)
            std::memcpy (&storage[(size_t) s2 * 2], data + (size_t) (done + n1) * 2, sizeof (float) * 2 * (size_t) n2);

        fifo.finishedWrite (n1 + n2);
        done += n1 + n2;
    }
}

void StreamReader::run()
{
    constexpr int bufferFloats = 8192;
    juce::HeapBlock<float> floats (bufferFloats);
    int failures = 0;

    while (! threadShouldExit())
    {
        {
            const juce::ScopedLock sl (procLock);
            if (threadShouldExit())
                break;

            proc = std::make_unique<juce::ChildProcess>();

            juce::StringArray args { "ffmpeg", "-nostdin", "-loglevel", "quiet",
                                     "-reconnect", "1", "-reconnect_streamed", "1",
                                     "-reconnect_delay_max", "5",
                                     "-i", url,
                                     "-vn", "-f", "f32le", "-ac", "2",
                                     "-ar", juce::String (juce::roundToInt (sampleRate)),
                                     "pipe:1" };

            if (! proc->start (args, juce::ChildProcess::wantStdOut))
            {
                proc.reset();
                state = Failed;
                wait (2500);
                continue;
            }
        }

        state = Connecting;
        bool gotData = false;
        int haveBytes = 0;

        while (! threadShouldExit())
        {
            auto* bytes = reinterpret_cast<char*> (floats.get());
            const int n = proc->readProcessOutput (bytes + haveBytes,
                                                   (int) (sizeof (float) * bufferFloats) - haveBytes);
            if (n <= 0)
                break;   // ffmpeg ended or was killed

            haveBytes += n;
            gotData = true;
            failures = 0;
            state = Receiving;

            const int frames = haveBytes / 8;   // 2 channels * 4 bytes
            if (frames > 0)
            {
                push (floats.get(), frames);
                const int used = frames * 8;
                haveBytes -= used;
                if (haveBytes > 0)
                    std::memmove (bytes, bytes + used, (size_t) haveBytes);
            }
        }

        {
            const juce::ScopedLock sl (procLock);
            if (proc != nullptr)
            {
                proc->kill();
                proc.reset();
            }
        }

        if (threadShouldExit())
            break;

        if (! gotData)
            ++failures;

        state = (failures >= 2) ? Failed : Retrying;
        wait (2500);
    }
}

//==============================================================================
// NetRadioProcessor
//==============================================================================
juce::AudioProcessorValueTreeState::ParameterLayout NetRadioProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "volume", 1 },
        "Volume",
        juce::NormalisableRange<float> (-60.0f, 12.0f, 0.1f),
        0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dB")));

    return layout;
}

NetRadioProcessor::NetRadioProcessor()
    : juce::AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", createLayout())
{
    storage.assign (2, 0.0f);
    volumeDb = apvts.getRawParameterValue ("volume");
}

NetRadioProcessor::~NetRadioProcessor()
{
    reader.stop();
}

bool NetRadioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void NetRadioProcessor::restartLocked()
{
    reader.stop();

    {
        const juce::SpinLock::ScopedLockType sl (audioLock);
        const int capacity = juce::jmax (1024, (int) (currentSampleRate * 6.0));
        storage.assign ((size_t) capacity * 2, 0.0f);
        fifo.setTotalSize (capacity);
        fifo.reset();
        primed = false;
    }

    if (wantPlay.load() && currentUrl.isNotEmpty() && currentSampleRate > 0.0)
        reader.begin (currentUrl, currentSampleRate);
}

void NetRadioProcessor::startStream (const juce::String& url)
{
    const juce::ScopedLock sl (control);
    currentUrl = url.trim();
    wantPlay = currentUrl.isNotEmpty();
    restartLocked();
}

void NetRadioProcessor::stopStream()
{
    const juce::ScopedLock sl (control);
    wantPlay = false;
    reader.stop();
    primed = false;
}

juce::String NetRadioProcessor::getUrl() const
{
    const juce::ScopedLock sl (control);
    return currentUrl;
}

void NetRadioProcessor::prepareToPlay (double sampleRate, int)
{
    const juce::ScopedLock sl (control);
    prebufferFrames = juce::jmax (1, (int) sampleRate);   // ~1 second before playback starts

    if (sampleRate != currentSampleRate)
    {
        currentSampleRate = sampleRate;
        restartLocked();
    }
    else if (wantPlay.load() && ! reader.isThreadRunning())
    {
        restartLocked();
    }
}

void NetRadioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    const int numSamples = buffer.getNumSamples();
    if (numSamples == 0 || buffer.getNumChannels() == 0)
        return;

    const juce::SpinLock::ScopedTryLockType lock (audioLock);
    if (! lock.isLocked() || ! wantPlay.load())
        return;

    const int ready = fifo.getNumReady();

    if (! primed.load())
    {
        if (ready >= prebufferFrames.load())
            primed = true;
        else
            return;
    }

    if (ready < numSamples)
    {
        primed = false;   // underrun: go silent and re-buffer
        return;
    }

    int s1 = 0, n1 = 0, s2 = 0, n2 = 0;
    fifo.prepareToRead (numSamples, s1, n1, s2, n2);

    const float gain = juce::Decibels::decibelsToGain (volumeDb->load());
    auto* left  = buffer.getWritePointer (0);
    auto* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : nullptr;

    auto copyBlock = [&] (int start, int count, int dest)
    {
        for (int i = 0; i < count; ++i)
        {
            left[dest + i] = storage[(size_t) (start + i) * 2] * gain;
            if (right != nullptr)
                right[dest + i] = storage[(size_t) (start + i) * 2 + 1] * gain;
        }
    };

    copyBlock (s1, n1, 0);
    if (n2 > 0)
        copyBlock (s2, n2, n1);

    fifo.finishedRead (n1 + n2);
}

juce::AudioProcessorEditor* NetRadioProcessor::createEditor()
{
    return new NetRadioEditor (*this);
}

void NetRadioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    {
        const juce::ScopedLock sl (control);
        state.setProperty ("url", currentUrl, nullptr);
        state.setProperty ("play", wantPlay.load(), nullptr);
    }

    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void NetRadioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
    {
        if (xml->hasTagName (apvts.state.getType()))
        {
            auto tree = juce::ValueTree::fromXml (*xml);
            apvts.replaceState (tree);

            const juce::String url = tree.getProperty ("url").toString();
            const bool play = (bool) tree.getProperty ("play", false);

            if (url.isNotEmpty() && play)
            {
                startStream (url);
            }
            else
            {
                const juce::ScopedLock sl (control);
                currentUrl = url;
            }
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new NetRadioProcessor();
}
