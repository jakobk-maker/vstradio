#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <cstring>

static const char* kUserAgent = "Mozilla/5.0 (X11; Linux x86_64) NetRadio";

//==============================================================================
// Library
//==============================================================================
juce::File Library::getFile()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
               .getChildFile ("NetRadio")
               .getChildFile ("library.json");
}

void Library::load()
{
    stations.clear();
    podcasts.clear();

    const auto file = getFile();

    if (! file.existsAsFile())
    {
        // First run: start with the stations we already know work.
        stations.add ({ "RTS La Premiere", "http://stream.srg-ssr.ch/srgssr/la-1ere/mp3/128" });
        stations.add ({ "SRF 4 News", "http://stream.srg-ssr.ch/srgssr/srf4news/mp3/128" });
        stations.add ({ "RFI Monde (French)", "http://live02.rfi.fr/rfimonde-32.mp3" });
        save();
        return;
    }

    const juce::var parsed = juce::JSON::parse (file);

    auto readList = [] (const juce::var& v, juce::Array<Entry>& out)
    {
        if (auto* arr = v.getArray())
        {
            for (auto& item : *arr)
            {
                Entry e;
                e.name = item["name"].toString();
                e.url = item["url"].toString();
                if (e.url.isNotEmpty())
                    out.add (e);
            }
        }
    };

    readList (parsed["stations"], stations);
    readList (parsed["podcasts"], podcasts);
}

void Library::save() const
{
    auto toVar = [] (const juce::Array<Entry>& list)
    {
        juce::Array<juce::var> arr;

        for (auto& e : list)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("name", e.name);
            o->setProperty ("url", e.url);
            arr.add (juce::var (o));
        }

        return juce::var (arr);
    };

    auto* root = new juce::DynamicObject();
    root->setProperty ("stations", toVar (stations));
    root->setProperty ("podcasts", toVar (podcasts));

    const auto file = getFile();
    file.getParentDirectory().createDirectory();
    file.replaceWithText (juce::JSON::toString (juce::var (root)));
}

//==============================================================================
// FeedFetcher
//==============================================================================
static void parseFeed (const juce::String& text, juce::Array<Entry>& out, juce::String& error)
{
    auto doc = juce::XmlDocument::parse (text);

    if (doc == nullptr)
    {
        error = "Couldn't read the feed (not valid RSS/XML)";
        return;
    }

    auto* channel = doc->getChildByName ("channel");

    if (channel == nullptr)
    {
        error = "No episodes found (not an RSS podcast feed)";
        return;
    }

    for (auto* item : channel->getChildWithTagNameIterator ("item"))
    {
        auto* enclosure = item->getChildByName ("enclosure");
        if (enclosure == nullptr)
            continue;

        const auto audioUrl = enclosure->getStringAttribute ("url").trim();
        if (! (audioUrl.startsWithIgnoreCase ("http://") || audioUrl.startsWithIgnoreCase ("https://")))
            continue;

        auto title = item->getChildElementAllSubText ("title", juce::String()).trim();
        if (title.isEmpty())
            title = audioUrl;

        Entry e;
        e.name = title;
        e.url = audioUrl;
        out.add (e);

        if (out.size() >= 200)
            break;
    }

    if (out.isEmpty())
        error = "No episodes found in this feed";
}

void FeedFetcher::fetch (const juce::String& feedUrl, Callback onDone)
{
    cancel();
    url = feedUrl;
    callback = std::move (onDone);
    startThread();
}

void FeedFetcher::cancel()
{
    signalThreadShouldExit();
    {
        const juce::ScopedLock sl (procLock);
        if (proc != nullptr)
            proc->kill();
    }
    stopThread (4000);
}

void FeedFetcher::run()
{
    juce::Array<Entry> episodes;
    juce::String error;
    bool started = false;

    juce::StringArray args { "curl", "-fsSL", "-A", kUserAgent,
                             "--max-time", "25", "--max-filesize", "20000000",
                             "--proto", "=http,https", "--proto-redir", "=http,https",
                             "--", url };
    {
        const juce::ScopedLock sl (procLock);
        if (threadShouldExit())
            return;

        proc = std::make_unique<juce::ChildProcess>();
        started = proc->start (args, juce::ChildProcess::wantStdOut);

        if (! started)
            proc.reset();
    }

    if (! started)
    {
        error = "Couldn't run curl. Install it with: sudo apt install curl";
    }
    else
    {
        const juce::String text = proc->readAllProcessOutput();

        {
            const juce::ScopedLock sl (procLock);
            proc.reset();
        }

        if (threadShouldExit())
            return;

        if (text.isEmpty())
            error = "Couldn't download the feed (check the URL, and that curl is installed)";
        else
            parseFeed (text, episodes, error);
    }

    if (threadShouldExit())
        return;

    if (callback)
        callback (episodes, error);
}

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

void StreamReader::begin (const juce::String& streamUrl, double hostSampleRate, bool reconnectWhenEnded)
{
    jassert (! isThreadRunning());
    url = streamUrl;
    sampleRate = hostSampleRate;
    reconnect = reconnectWhenEnded;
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

    auto idleUntilStopped = [this]
    {
        while (! threadShouldExit())
            wait (500);
    };

    while (! threadShouldExit())
    {
        juce::StringArray args { "ffmpeg", "-nostdin", "-loglevel", "quiet",
                                 "-user_agent", kUserAgent,
                                 "-reconnect", "1", "-reconnect_streamed", "1",
                                 "-reconnect_delay_max", "5",
                                 "-i", url,
                                 "-vn", "-f", "f32le", "-ac", "2",
                                 "-ar", juce::String (juce::roundToInt (sampleRate)),
                                 "pipe:1" };
        bool started = false;
        {
            const juce::ScopedLock sl (procLock);
            if (threadShouldExit())
                break;

            proc = std::make_unique<juce::ChildProcess>();
            started = proc->start (args, juce::ChildProcess::wantStdOut);

            if (! started)
                proc.reset();
        }

        if (! started)
        {
            state = Failed;

            if (! reconnect)
            {
                idleUntilStopped();
                break;
            }

            wait (2500);
            continue;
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

        if (! reconnect)
        {
            // Podcast episode: play once, then stay idle (no looping).
            state = gotData ? Finished : Failed;
            idleUntilStopped();
            break;
        }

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
        reader.begin (currentUrl, currentSampleRate, currentLive);
}

void NetRadioProcessor::startStream (const juce::String& url, const juce::String& title, bool live)
{
    const juce::ScopedLock sl (control);
    currentUrl = url.trim();
    currentTitle = title;
    currentLive = live;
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

juce::String NetRadioProcessor::getTitle() const
{
    const juce::ScopedLock sl (control);
    return currentTitle;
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
        primed = false;   // underrun (or end of an episode): go silent and re-buffer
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
        state.setProperty ("title", currentTitle, nullptr);
        state.setProperty ("live", currentLive, nullptr);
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
            const juce::String title = tree.getProperty ("title").toString();
            const bool live = (bool) tree.getProperty ("live", true);
            const bool play = (bool) tree.getProperty ("play", false);

            if (url.isNotEmpty() && play)
            {
                startStream (url, title, live);
            }
            else
            {
                const juce::ScopedLock sl (control);
                currentUrl = url;
                currentTitle = title;
                currentLive = live;
            }
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new NetRadioProcessor();
}
