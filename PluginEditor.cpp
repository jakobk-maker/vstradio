#include "PluginEditor.h"

//==============================================================================
// DeckPanel
//==============================================================================
DeckPanel::DeckPanel (NetRadioProcessor& p, int deckIndex)
    : proc (p), index (deckIndex)
{
    const juce::String num (index + 1);

    selectButton.setButtonText (num);
    selectButton.setClickingTogglesState (false);
    selectButton.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff3a7bd5));
    selectButton.onClick = [this] { if (onSelected) onSelected (index); };
    addAndMakeVisible (selectButton);

    infoLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (infoLabel);

    playStopButton.onClick = [this]
    {
        auto& d = proc.getDeck (index);

        if (d.isWanted())
        {
            proc.stopDeck (index);
        }
        else
        {
            const auto src = d.getSource();
            if (src.isNotEmpty())
                proc.startDeck (index, src, d.getTitle(), d.isLive());
        }
    };
    addAndMakeVisible (playStopButton);

    addAndMakeVisible (muteButton);
    addAndMakeVisible (keepPitchButton);

    volLabel.setText ("Vol (dB)", juce::dontSendNotification);
    speedLabel.setText ("Speed", juce::dontSendNotification);
    addAndMakeVisible (volLabel);
    addAndMakeVisible (speedLabel);

    volumeSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    volumeSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 54, 20);
    addAndMakeVisible (volumeSlider);

    speedSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    speedSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 54, 20);
    addAndMakeVisible (speedSlider);

    volumeAttachment = std::make_unique<SliderAttachment> (proc.apvts, "vol" + num, volumeSlider);
    speedAttachment  = std::make_unique<SliderAttachment> (proc.apvts, "speed" + num, speedSlider);
    muteAttachment   = std::make_unique<ButtonAttachment> (proc.apvts, "mute" + num, muteButton);
    keepAttachment   = std::make_unique<ButtonAttachment> (proc.apvts, "keep" + num, keepPitchButton);

    refresh();
}

void DeckPanel::setSelected (bool shouldBeSelected)
{
    selected = shouldBeSelected;
    selectButton.setToggleState (selected, juce::dontSendNotification);
    repaint();
}

void DeckPanel::mouseDown (const juce::MouseEvent&)
{
    if (onSelected)
        onSelected (index);
}

void DeckPanel::filesDropped (const juce::StringArray& files, int, int)
{
    if (files.isEmpty())
        return;

    const juce::File f (files[0]);

    if (f.existsAsFile())
        proc.startDeck (index, f.getFullPathName(), f.getFileNameWithoutExtension(), false);

    if (onSelected)
        onSelected (index);
}

juce::String DeckPanel::formatTime (double seconds)
{
    const int total = juce::jmax (0, (int) seconds);
    const int h = total / 3600;
    const int m = (total / 60) % 60;
    const int s = total % 60;

    return h > 0 ? juce::String::formatted ("%d:%02d:%02d", h, m, s)
                 : juce::String::formatted ("%d:%02d", m, s);
}

juce::String DeckPanel::statusText() const
{
    auto& d = proc.getDeck (index);
    const auto title = d.getTitle();

    if (! d.isWanted())
        return d.getSource().isEmpty() ? juce::String ("Empty - pick a source and press Play on channel")
                                       : "Stopped: " + title;

    const int st = d.getReaderState();
    juce::String s;

    if (st == StreamReader::Connecting)
        s = "Connecting...";
    else if (st == StreamReader::Retrying)
        s = "Reconnecting...";
    else if (st == StreamReader::Failed)
        return "Can't open this source. Check the URL / file and that ffmpeg is installed.";
    else if (st == StreamReader::Finished)
        s = d.isPrimed() ? "Playing" : "Finished";
    else if (st == StreamReader::Receiving)
        s = d.isPrimed() ? "Playing" : "Buffering...";
    else
        return "Stopped";

    if (title.isNotEmpty())
        s << ": " << title;

    if (! d.isLive())
        s << "   [" << formatTime (d.getPositionSeconds()) << "]";

    return s;
}

void DeckPanel::refresh()
{
    auto& d = proc.getDeck (index);

    infoLabel.setText (statusText(), juce::dontSendNotification);
    playStopButton.setButtonText (d.isWanted() ? "Stop" : "Play");
    playStopButton.setEnabled (d.isWanted() || d.getSource().isNotEmpty());

    // Live radio can't be sped up, so grey those controls out for it.
    const bool canChangeSpeed = ! d.isLive();
    speedSlider.setEnabled (canChangeSpeed);
    keepPitchButton.setEnabled (canChangeSpeed);
}

void DeckPanel::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();

    g.setColour (juce::Colour (selected ? 0xff2c3e55 : 0xff2a2f35));
    g.fillRoundedRectangle (bounds, 6.0f);

    if (selected)
    {
        g.setColour (juce::Colour (0xff4a90e2));
        g.drawRoundedRectangle (bounds.reduced (0.75f), 6.0f, 1.5f);
    }
}

void DeckPanel::resized()
{
    auto r = getLocalBounds().reduced (8, 6);

    auto row1 = r.removeFromTop (26);
    selectButton.setBounds (row1.removeFromLeft (30));
    row1.removeFromLeft (8);
    playStopButton.setBounds (row1.removeFromRight (64));
    row1.removeFromRight (8);
    infoLabel.setBounds (row1);

    r.removeFromTop (8);

    auto row2 = r.removeFromTop (26);
    muteButton.setBounds (row2.removeFromLeft (66));
    volLabel.setBounds (row2.removeFromLeft (62));
    volumeSlider.setBounds (row2.removeFromLeft (190));
    row2.removeFromLeft (10);
    speedLabel.setBounds (row2.removeFromLeft (48));
    speedSlider.setBounds (row2.removeFromLeft (190));
    row2.removeFromLeft (8);
    keepPitchButton.setBounds (row2);
}

//==============================================================================
// NetRadioEditor
//==============================================================================
NetRadioEditor::NetRadioEditor (NetRadioProcessor& p)
    : juce::AudioProcessorEditor (&p), proc (p)
{
    proc.library.load();   // pick up changes made by other instances

    nameBox.setMultiLine (false);
    nameBox.setReturnKeyStartsNewLine (false);
    nameBox.setTextToShowWhenEmpty ("Name (optional)", juce::Colours::grey);
    addAndMakeVisible (nameBox);

    urlBox.setMultiLine (false);
    urlBox.setReturnKeyStartsNewLine (false);
    urlBox.setTextToShowWhenEmpty ("Stream / feed URL, or a file path", juce::Colours::grey);
    urlBox.onReturnKey = [this] { playOnTarget(); };
    addAndMakeVisible (urlBox);

    pasteButton.onClick = [this]
    {
        urlBox.setText (juce::SystemClipboard::getTextFromClipboard().trim(), false);
    };
    addAndMakeVisible (pasteButton);

    browseButton.onClick = [this] { browseForFile(); };
    addAndMakeVisible (browseButton);

    playButton.onClick = [this] { playOnTarget(); };
    addAndMakeVisible (playButton);

    liveToggle.setToggleState (true, juce::dontSendNotification);
    addAndMakeVisible (liveToggle);

    statusLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (statusLabel);

    masterLabel.setText ("Master", juce::dontSendNotification);
    masterLabel.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (masterLabel);

    masterSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    masterSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 54, 20);
    addAndMakeVisible (masterSlider);
    masterAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        proc.apvts, "master", masterSlider);

    // Decks
    for (int i = 0; i < kNumDecks; ++i)
    {
        auto* panel = panels.add (new DeckPanel (proc, i));
        panel->onSelected = [this] (int idx) { setTargetDeck (idx); };
        addAndMakeVisible (panel);
    }

    // Page selector
    stationsTab.onClick = [this] { setPage (Page::stations); };
    podcastsTab.onClick = [this] { setPage (Page::podcasts); };
    addAndMakeVisible (stationsTab);
    addAndMakeVisible (podcastsTab);

    // Stations page
    stationList.setModel (&stationModel);
    stationList.setRowHeight (24);
    stationModel.onSelect = [this] (int row)
    {
        if (juce::isPositiveAndBelow (row, stationModel.items.size()))
        {
            nameBox.setText (stationModel.items.getReference (row).name, false);
            urlBox.setText (stationModel.items.getReference (row).url, false);
            liveToggle.setToggleState (true, juce::dontSendNotification);
        }
    };
    stationModel.onDoubleClick = [this] (int row)
    {
        playEntry (stationModel.items[row], true);
    };
    addAndMakeVisible (stationList);

    saveStationButton.onClick = [this] { saveEntry (proc.library.stations); };
    removeStationButton.onClick = [this] { removeSelected (proc.library.stations, stationList); };
    addAndMakeVisible (saveStationButton);
    addAndMakeVisible (removeStationButton);

    // Podcasts page
    podcastList.setModel (&podcastModel);
    podcastList.setRowHeight (24);
    episodeList.setModel (&episodeModel);
    episodeList.setRowHeight (24);

    podcastModel.onSelect = [this] (int row)
    {
        if (juce::isPositiveAndBelow (row, podcastModel.items.size()))
        {
            const auto e = podcastModel.items[row];
            nameBox.setText (e.name, false);
            urlBox.setText (e.url, false);
            fetchEpisodes (e.url);
        }
    };
    episodeModel.onDoubleClick = [this] (int row)
    {
        playEntry (episodeModel.items[row], false);
    };
    addAndMakeVisible (podcastList);
    addAndMakeVisible (episodeList);

    savePodcastButton.onClick = [this] { saveEntry (proc.library.podcasts); };
    removePodcastButton.onClick = [this] { removeSelected (proc.library.podcasts, podcastList); };
    loadFeedButton.onClick = [this]
    {
        const auto feed = urlBox.getText().trim();
        if (isHttpUrl (feed))
            fetchEpisodes (feed);
        else
            showMessage ("Paste a podcast RSS feed URL first");
    };
    addAndMakeVisible (savePodcastButton);
    addAndMakeVisible (removePodcastButton);
    addAndMakeVisible (loadFeedButton);

    episodeStatus.setJustificationType (juce::Justification::centredLeft);
    episodeStatus.setText ("Select a podcast, double-click an episode to play it on the selected channel",
                           juce::dontSendNotification);
    addAndMakeVisible (episodeStatus);

    refreshLists();
    setPage (Page::stations);
    setTargetDeck (0);

    setSize (720, 700);
    timerCallback();
    startTimerHz (4);
}

NetRadioEditor::~NetRadioEditor()
{
    stopTimer();
    fetcher.cancel();
}

bool NetRadioEditor::isHttpUrl (const juce::String& s)
{
    return s.startsWithIgnoreCase ("http://") || s.startsWithIgnoreCase ("https://");
}

juce::File NetRadioEditor::resolveLocalPath (const juce::String& s)
{
    if (s.startsWith ("file://"))
        return juce::File (juce::URL::removeEscapeChars (s.substring (7)));

    if (s.startsWith ("~/"))
        return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile (s.substring (2));

    if (s.startsWith ("/"))
        return juce::File (s);

    return {};
}

void NetRadioEditor::showMessage (const juce::String& text)
{
    message = text;
    messageTicks = 16;   // about 4 seconds
    timerCallback();
}

void NetRadioEditor::setTargetDeck (int idx)
{
    targetDeck = juce::jlimit (0, kNumDecks - 1, idx);

    for (int i = 0; i < panels.size(); ++i)
        panels[i]->setSelected (i == targetDeck);

    playButton.setButtonText ("Play on channel " + juce::String (targetDeck + 1));
}

void NetRadioEditor::setPage (Page p)
{
    page = p;
    const bool st = (p == Page::stations);

    stationList.setVisible (st);
    saveStationButton.setVisible (st);
    removeStationButton.setVisible (st);

    podcastList.setVisible (! st);
    episodeList.setVisible (! st);
    savePodcastButton.setVisible (! st);
    removePodcastButton.setVisible (! st);
    loadFeedButton.setVisible (! st);
    episodeStatus.setVisible (! st);

    stationsTab.setToggleState (st, juce::dontSendNotification);
    podcastsTab.setToggleState (! st, juce::dontSendNotification);
}

void NetRadioEditor::refreshLists()
{
    stationModel.items = proc.library.stations;
    stationList.updateContent();
    stationList.repaint();

    podcastModel.items = proc.library.podcasts;
    podcastList.updateContent();
    podcastList.repaint();
}

void NetRadioEditor::playEntry (const Entry& entry, bool live)
{
    if (! isHttpUrl (entry.url))
    {
        showMessage ("That entry's URL must start with http:// or https://");
        return;
    }

    message.clear();
    messageTicks = 0;
    proc.startDeck (targetDeck, entry.url, entry.name.isEmpty() ? entry.url : entry.name, live);
}

void NetRadioEditor::playOnTarget()
{
    const auto text = urlBox.getText().trim().unquoted();
    const auto name = nameBox.getText().trim();

    if (isHttpUrl (text))
    {
        message.clear();
        messageTicks = 0;
        proc.startDeck (targetDeck, text, name.isEmpty() ? text : name, liveToggle.getToggleState());
        return;
    }

    const auto file = resolveLocalPath (text);

    if (file.existsAsFile())
    {
        message.clear();
        messageTicks = 0;
        proc.startDeck (targetDeck, file.getFullPathName(),
                        name.isEmpty() ? file.getFileNameWithoutExtension() : name, false);
        return;
    }

    showMessage (text.isEmpty() ? "Paste a stream URL or choose a file first"
                                : "Not an http(s) URL, and no such file");
}

void NetRadioEditor::browseForFile()
{
    chooser = std::make_unique<juce::FileChooser> (
        "Choose an audio file",
        juce::File::getSpecialLocation (juce::File::userMusicDirectory),
        "*.mp3;*.wav;*.flac;*.ogg;*.oga;*.opus;*.m4a;*.aac;*.wma;*.aif;*.aiff;*.mp4;*.mkv");

    juce::Component::SafePointer<NetRadioEditor> safe (this);

    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe] (const juce::FileChooser& fc)
    {
        if (safe == nullptr)
            return;

        const auto f = fc.getResult();

        if (! f.existsAsFile())
            return;

        safe->urlBox.setText (f.getFullPathName(), false);
        safe->nameBox.setText (f.getFileNameWithoutExtension(), false);
        safe->liveToggle.setToggleState (false, juce::dontSendNotification);
        safe->proc.startDeck (safe->targetDeck, f.getFullPathName(), f.getFileNameWithoutExtension(), false);
    });
}

void NetRadioEditor::saveEntry (juce::Array<Entry>& list)
{
    const auto url = urlBox.getText().trim();

    if (! isHttpUrl (url))
    {
        showMessage ("Only http:// or https:// URLs can be saved");
        return;
    }

    auto name = nameBox.getText().trim();
    if (name.isEmpty())
        name = url;

    for (auto& e : list)
    {
        if (e.url == url)
        {
            e.name = name;   // same URL already saved: just update its name
            proc.library.save();
            refreshLists();
            showMessage ("Saved");
            return;
        }
    }

    Entry e;
    e.name = name;
    e.url = url;
    list.add (e);

    proc.library.save();
    refreshLists();
    showMessage ("Saved");
}

void NetRadioEditor::removeSelected (juce::Array<Entry>& list, juce::ListBox& box)
{
    const int row = box.getSelectedRow();

    if (! juce::isPositiveAndBelow (row, list.size()))
    {
        showMessage ("Select an entry in the list first");
        return;
    }

    list.remove (row);
    proc.library.save();
    box.deselectAllRows();
    refreshLists();
}

void NetRadioEditor::fetchEpisodes (const juce::String& feedUrl)
{
    episodeModel.items.clear();
    episodeList.updateContent();
    episodeList.repaint();
    episodeStatus.setText ("Loading episodes...", juce::dontSendNotification);

    const int id = ++fetchId;
    juce::Component::SafePointer<NetRadioEditor> safe (this);

    fetcher.fetch (feedUrl, [safe, id] (juce::Array<Entry> episodes, juce::String error)
    {
        juce::MessageManager::callAsync ([safe, id, episodes, error]
        {
            if (safe == nullptr || id != safe->fetchId)
                return;

            safe->episodeModel.items = episodes;
            safe->episodeList.updateContent();
            safe->episodeList.repaint();
            safe->episodeStatus.setText (error.isNotEmpty()
                                             ? error
                                             : juce::String (episodes.size()) + " episodes - double-click to play",
                                         juce::dontSendNotification);
        });
    });
}

void NetRadioEditor::timerCallback()
{
    if (messageTicks > 0 && --messageTicks == 0)
        message.clear();

    statusLabel.setText (message, juce::dontSendNotification);

    for (auto* panel : panels)
        panel->refresh();
}

void NetRadioEditor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff202428));
    g.setColour (juce::Colours::white);
    g.setFont (juce::FontOptions (18.0f, juce::Font::bold));
    g.drawText ("NetRadio", 12, 8, 200, 24, juce::Justification::centredLeft);
}

void NetRadioEditor::resized()
{
    auto area = getLocalBounds().reduced (12);

    auto titleRow = area.removeFromTop (28);
    auto masterArea = titleRow.removeFromRight (260);
    masterLabel.setBounds (masterArea.removeFromLeft (60));
    masterSlider.setBounds (masterArea);

    auto row1 = area.removeFromTop (28);
    browseButton.setBounds (row1.removeFromRight (110));
    row1.removeFromRight (6);
    pasteButton.setBounds (row1.removeFromRight (64));
    row1.removeFromRight (8);
    nameBox.setBounds (row1.removeFromLeft (170));
    row1.removeFromLeft (8);
    urlBox.setBounds (row1);

    area.removeFromTop (8);
    auto row2 = area.removeFromTop (28);
    playButton.setBounds (row2.removeFromLeft (130));
    row2.removeFromLeft (10);
    liveToggle.setBounds (row2.removeFromLeft (110));
    row2.removeFromLeft (10);
    statusLabel.setBounds (row2);

    area.removeFromTop (8);

    for (auto* panel : panels)
    {
        panel->setBounds (area.removeFromTop (76));
        area.removeFromTop (6);
    }

    area.removeFromTop (2);
    auto tabs = area.removeFromTop (28);
    stationsTab.setBounds (tabs.removeFromLeft (120));
    tabs.removeFromLeft (6);
    podcastsTab.setBounds (tabs.removeFromLeft (120));

    area.removeFromTop (6);
    auto bottom = area.removeFromBottom (28);
    area.removeFromBottom (6);

    // Stations page
    stationList.setBounds (area);

    auto b1 = bottom;
    saveStationButton.setBounds (b1.removeFromLeft (150));
    b1.removeFromLeft (8);
    removeStationButton.setBounds (b1.removeFromLeft (90));

    // Podcasts page
    auto lists = area;
    podcastList.setBounds (lists.removeFromLeft (lists.getWidth() * 4 / 10));
    lists.removeFromLeft (8);
    episodeList.setBounds (lists);

    auto b2 = bottom;
    savePodcastButton.setBounds (b2.removeFromLeft (150));
    b2.removeFromLeft (8);
    removePodcastButton.setBounds (b2.removeFromLeft (90));
    b2.removeFromLeft (8);
    loadFeedButton.setBounds (b2.removeFromLeft (90));
    b2.removeFromLeft (8);
    episodeStatus.setBounds (b2);
}
