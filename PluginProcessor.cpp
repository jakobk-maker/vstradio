#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <cstring>

static const char* kUserAgent = "Mozilla/5.0 (X11; Linux x86_64) NetRadio";

static bool isHttpSource (const juce::String& s)
{
    return s.startsWithIgnoreCase ("http://") || s.startsWithIgnoreCase ("https://");
}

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
        if (! isHttpSource (audioUrl))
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
StreamReader::StreamReader (FrameRing& ringToFill)
    : juce::Thread ("NetRadio reader"), ring (ringToFill)
{
}

StreamReader::~StreamReader()
{
    stop();
}

void StreamReader::begin (const juce::String& source, bool live, double hostSampleRate,
                          double startSeconds, double tempo)
{
    jassert (! isThreadRunning());
    sourceToPlay = source;
    isLive = live;
    sampleRate = hostSampleRate;
    startAt = startSeconds;
    atempo = tempo;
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
        const int space = (int) juce::jmin ((juce::int64) (numFrames - done), ring.writable());

        if (space <= 0)
        {
            wait (10);   // buffer full: wait for the audio thread to drain it
            continue;
        }

        ring.write (data + (size_t) done * 2, space);
        done += space;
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

    const bool http = isHttpSource (sourceToPlay);

    while (! threadShouldExit())
    {
        juce::StringArray args;
        args.add ("ffmpeg");
        args.add ("-nostdin");
        args.add ("-loglevel");
        args.add ("quiet");

        if (http)
        {
            args.add ("-user_agent");
            args.add (kUserAgent);
            args.add ("-reconnect");
            args.add ("1");
            args.add ("-reconnect_streamed");
            args.add ("1");
            args.add ("-reconnect_delay_max");
            args.add ("5");
        }

        if (! isLive && startAt > 0.5)
        {
            args.add ("-ss");
            args.add (juce::String (startAt, 3));
        }

        args.add ("-i");
        args.add (http ? sourceToPlay : "file:" + sourceToPlay);
        args.add ("-vn");

        if (std::abs (atempo - 1.0) > 0.005)
        {
            args.add ("-af");
            args.add ("atempo=" + juce::String (atempo, 4));
        }

        args.add ("-f");
        args.add ("f32le");
        args.add ("-ac");
        args.add ("2");
        args.add ("-ar");
        args.add (juce::String (juce::roundToInt (sampleRate)));
        args.add ("pipe:1");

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

            if (! isLive)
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

        if (! isLive)
        {
            // File or episode: play once, then stay idle (no looping).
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
// Deck
//==============================================================================
Deck::~Deck()
{
    reader.stop();
}

juce::String Deck::getSource() const
{
    const juce::ScopedLock sl (control);
    return source;
}

juce::String Deck::getTitle() const
{
    const juce::ScopedLock sl (control);
    return title;
}

double Deck::positionLocked() const
{
    if (sampleRate <= 0.0)
        return startOffset;

    return startOffset + (double) ring.getReadPos() / sampleRate * runTempo;
}

double Deck::getPositionSeconds() const
{
    const juce::ScopedLock sl (control);
    return positionLocked();
}

void Deck::restartAt (double startSeconds, double tempo, bool shouldPlay)
{
    reader.stop();

    {
        const juce::SpinLock::ScopedLockType sl (audioLock);
        ring.setCapacity (juce::jmax (4096, (int) (sampleRate * 6.0)));
        primed = false;
        phase = 0.0;
        wantPlay = shouldPlay;
    }

    startOffset = startSeconds;
    runTempo = tempo;
    pendingTempo = tempo;
    pendingTicks = 0;
    prebuffer = juce::jmax (1, (int) (sampleRate * (live.load() ? 1.0 : 0.3)));

    if (shouldPlay && source.isNotEmpty() && sampleRate > 0.0)
        reader.begin (source, live.load(), sampleRate, startOffset, runTempo);
}

void Deck::prepare (double sr)
{
    const juce::ScopedLock sl (control);

    if (sr != sampleRate)
    {
        const double pos = positionLocked();
        sampleRate = sr;
        restartAt (live.load() ? 0.0 : pos, runTempo, wantPlay.load());
    }
    else if (wantPlay.load() && ! reader.isThreadRunning())
    {
        restartAt (live.load() ? 0.0 : positionLocked(), runTempo, true);
    }
}

void Deck::start (const juce::String& src, const juce::String& newTitle, bool isLive,
                  double startSeconds, double tempo)
{
    const juce::ScopedLock sl (control);

    wantPlay = false;   // keep the audio thread quiet while we switch
    source = src.trim();
    title = newTitle;
    live = isLive;

    restartAt (isLive ? 0.0 : startSeconds, isLive ? 1.0 : tempo, source.isNotEmpty());
}

void Deck::stop()
{
    const juce::ScopedLock sl (control);
    wantPlay = false;
    reader.stop();
    primed = false;
}

void Deck::updateTempo (bool keepPitch, double speed)
{
    const juce::ScopedLock sl (control);

    if (! wantPlay.load() || live.load() || source.isEmpty())
        return;

    const int st = reader.getState();
    if (st == StreamReader::Finished || st == StreamReader::Failed)
        return;

    // With "keep pitch" the speed is done by ffmpeg, which has to be restarted
    // (at the current position) when the speed changes. Without it, the audio
    // thread resamples, so ffmpeg always runs at normal speed.
    const double wanted = keepPitch ? speed : 1.0;

    if (std::abs (wanted - runTempo) < 0.005)
    {
        pendingTempo = runTempo;
        pendingTicks = 0;
        return;
    }

    if (std::abs (wanted - pendingTempo) > 0.001)
    {
        pendingTempo = wanted;   // still changing: wait until it settles
        pendingTicks = 0;
        return;
    }

    if (++pendingTicks < 2)
        return;

    restartAt (positionLocked(), wanted, true);
}

void Deck::mix (float* left, float* right, int numSamples, float targetGain,
                double speed, bool keepPitch)
{
    const juce::SpinLock::ScopedTryLockType lock (audioLock);

    if (! lock.isLocked() || ! wantPlay.load())
    {
        lastGain = targetGain;
        return;
    }

    const bool finished = reader.getState() == StreamReader::Finished;
    const juce::int64 avail = ring.readable();

    if (finished && avail <= 1)
    {
        primed = false;   // reached the end of the file / episode
        return;
    }

    if (! primed.load())
    {
        if (avail >= (juce::int64) prebuffer.load() || finished)
            primed = true;
        else
            return;
    }

    // Live decks and "keep pitch" decks read the buffer at normal speed.
    // Otherwise the buffer is read faster/slower, which also shifts the pitch.
    const bool tape = ! live.load() && ! keepPitch;
    const double step = tape ? juce::jlimit (0.5, 2.0, speed) : 1.0;
    const juce::int64 needed = (juce::int64) std::ceil ((double) numSamples * step) + 2;

    if (avail < needed && ! finished)
    {
        primed = false;   // underrun: go silent and re-buffer
        return;
    }

    float g = lastGain;
    const float dg = (targetGain - lastGain) / (float) numSamples;
    double ph = phase;
    juce::int64 consumed = 0;

    for (int i = 0; i < numSamples; ++i)
    {
        if (consumed + 1 >= avail)
            break;

        float l0 = 0.0f, r0 = 0.0f, l1 = 0.0f, r1 = 0.0f;
        ring.frameAt (consumed, l0, r0);
        ring.frameAt (consumed + 1, l1, r1);

        const float f = (float) ph;
        g += dg;

        left[i] += (l0 + (l1 - l0) * f) * g;
        if (right != nullptr)
            right[i] += (r0 + (r1 - r0) * f) * g;

        ph += step;
        const juce::int64 whole = (juce::int64) ph;
        ph -= (double) whole;
        consumed += whole;
    }

    ring.advance (consumed);
    phase = ph;
    lastGain = targetGain;
}

//==============================================================================
// NetRadioProcessor
//==============================================================================
juce::AudioProcessorValueTreeState::ParameterLayout NetRadioProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    for (int i = 1; i <= kNumDecks; ++i)
    {
        const juce::String n (i);

        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { "vol" + n, 1 },
            "Channel " + n + " Volume",
            juce::NormalisableRange<float> (-60.0f, 12.0f, 0.1f),
            0.0f,
            juce::AudioParameterFloatAttributes().withLabel ("dB")));

        juce::NormalisableRange<float> speedRange (0.5f, 2.0f, 0.01f);
        speedRange.setSkewForCentre (1.0f);

        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { "speed" + n, 1 },
            "Channel " + n + " Speed",
            speedRange,
            1.0f,
            juce::AudioParameterFloatAttributes().withLabel ("x")));

        layout.add (std::make_unique<juce::AudioParameterBool> (
            juce::ParameterID { "mute" + n, 1 },
            "Channel " + n + " Mute",
            false));

        layout.add (std::make_unique<juce::AudioParameterBool> (
            juce::ParameterID { "keep" + n, 1 },
            "Channel " + n + " Keep Pitch",
            true));
    }

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "master", 1 },
        "Master Volume",
        juce::NormalisableRange<float> (-60.0f, 12.0f, 0.1f),
        0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dB")));

    return layout;
}

NetRadioProcessor::NetRadioProcessor()
    : juce::AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", createLayout())
{
    for (int i = 0; i < kNumDecks; ++i)
    {
        const juce::String n (i + 1);
        volumeParam[i] = apvts.getRawParameterValue ("vol" + n);
        speedParam[i]  = apvts.getRawParameterValue ("speed" + n);
        muteParam[i]   = apvts.getRawParameterValue ("mute" + n);
        keepParam[i]   = apvts.getRawParameterValue ("keep" + n);
    }

    masterParam = apvts.getRawParameterValue ("master");

    startTimer (250);
}

NetRadioProcessor::~NetRadioProcessor()
{
    stopTimer();
}

void NetRadioProcessor::timerCallback()
{
    for (int i = 0; i < kNumDecks; ++i)
        decks[(size_t) i].updateTempo (keepParam[i]->load() > 0.5f, (double) speedParam[i]->load());
}

bool NetRadioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void NetRadioProcessor::startDeck (int index, const juce::String& source,
                                   const juce::String& title, bool live)
{
    if (! juce::isPositiveAndBelow (index, kNumDecks))
        return;

    const bool keep = keepParam[index]->load() > 0.5f;
    const double tempo = (! live && keep) ? (double) speedParam[index]->load() : 1.0;

    decks[(size_t) index].start (source, title, live, 0.0, tempo);
}

void NetRadioProcessor::stopDeck (int index)
{
    if (juce::isPositiveAndBelow (index, kNumDecks))
        decks[(size_t) index].stop();
}

void NetRadioProcessor::prepareToPlay (double sampleRate, int)
{
    for (auto& d : decks)
        d.prepare (sampleRate);
}

void NetRadioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    const int numSamples = buffer.getNumSamples();
    if (numSamples == 0 || buffer.getNumChannels() == 0)
        return;

    float* left = buffer.getWritePointer (0);
    float* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : nullptr;

    for (int i = 0; i < kNumDecks; ++i)
    {
        const bool muted = muteParam[i]->load() > 0.5f;
        const float gain = muted ? 0.0f
                                 : juce::Decibels::decibelsToGain (volumeParam[i]->load(), -59.5f);

        decks[(size_t) i].mix (left, right, numSamples, gain,
                               (double) speedParam[i]->load(),
                               keepParam[i]->load() > 0.5f);
    }

    const float master = juce::Decibels::decibelsToGain (masterParam->load(), -59.5f);
    buffer.applyGainRamp (0, numSamples, lastMaster, master);
    lastMaster = master;
}

juce::AudioProcessorEditor* NetRadioProcessor::createEditor()
{
    return new NetRadioEditor (*this);
}

void NetRadioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();

    for (int i = 0; i < kNumDecks; ++i)
    {
        const juce::String key = "d" + juce::String (i);
        auto& d = decks[(size_t) i];

        state.setProperty (key + "url", d.getSource(), nullptr);
        state.setProperty (key + "title", d.getTitle(), nullptr);
        state.setProperty (key + "live", d.isLive(), nullptr);
        state.setProperty (key + "play", d.isWanted(), nullptr);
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

            for (int i = 0; i < kNumDecks; ++i)
            {
                const juce::String key = "d" + juce::String (i);

                const juce::String url = tree.getProperty (key + "url").toString();
                const juce::String title = tree.getProperty (key + "title").toString();
                const bool live = (bool) tree.getProperty (key + "live", true);
                const bool play = (bool) tree.getProperty (key + "play", false);

                if (url.isEmpty())
                    continue;

                if (play)
                {
                    startDeck (i, url, title, live);
                }
                else
                {
                    // Remember the source (so Play works) without starting it.
                    startDeck (i, url, title, live);
                    stopDeck (i);
                }
            }
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new NetRadioProcessor();
}
