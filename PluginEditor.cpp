#include "PluginEditor.h"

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
    urlBox.setTextToShowWhenEmpty ("Stream or feed URL (http:// or https://)", juce::Colours::grey);
    urlBox.setText (proc.getUrl(), false);
    nameBox.setText (proc.getTitle(), false);
    urlBox.onReturnKey = [this] { startFromBox(); };
    addAndMakeVisible (urlBox);

    pasteButton.onClick = [this]
    {
        urlBox.setText (juce::SystemClipboard::getTextFromClipboard().trim(), false);
    };
    addAndMakeVisible (pasteButton);

    playButton.onClick = [this]
    {
        if (proc.isWanted())
            proc.stopStream();
        else
            startFromBox();
    };
    addAndMakeVisible (playButton);

    statusLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (statusLabel);

    volumeLabel.setText ("Volume", juce::dontSendNotification);
    addAndMakeVisible (volumeLabel);

    volumeSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    volumeSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 70, 20);
    addAndMakeVisible (volumeSlider);
    volumeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        proc.apvts, "volume", volumeSlider);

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
        }
    };
    stationModel.onDoubleClick = [this] (int row)
    {
        const auto e = stationModel.items[row];
        nameBox.setText (e.name, false);
        urlBox.setText (e.url, false);
        playUrl (e.url, e.name, true);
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
        const auto e = episodeModel.items[row];
        playUrl (e.url, e.name, false);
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
    episodeStatus.setText ("Select a podcast, double-click an episode to play", juce::dontSendNotification);
    addAndMakeVisible (episodeStatus);

    refreshLists();
    setPage (Page::stations);

    setSize (620, 520);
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

void NetRadioEditor::showMessage (const juce::String& text)
{
    message = text;
    messageTicks = 16;   // about 4 seconds
    timerCallback();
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

void NetRadioEditor::playUrl (const juce::String& url, const juce::String& title, bool live)
{
    const auto trimmed = url.trim();

    if (! isHttpUrl (trimmed))
    {
        showMessage ("URL must start with http:// or https://");
        return;
    }

    message.clear();
    messageTicks = 0;
    proc.startStream (trimmed, title, live);
}

void NetRadioEditor::startFromBox()
{
    playUrl (urlBox.getText(), nameBox.getText().trim(), true);
}

void NetRadioEditor::saveEntry (juce::Array<Entry>& list)
{
    const auto url = urlBox.getText().trim();

    if (! isHttpUrl (url))
    {
        showMessage ("URL must start with http:// or https://");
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

juce::String NetRadioEditor::statusText() const
{
    if (! proc.isWanted())
        return "Stopped";

    juce::String s;

    switch (proc.getReaderState())
    {
        case StreamReader::Connecting: s = "Connecting..."; break;
        case StreamReader::Receiving:  s = proc.isPrimed() ? "Playing" : "Buffering..."; break;
        case StreamReader::Retrying:   s = "Stream ended, reconnecting..."; break;
        case StreamReader::Finished:   s = proc.isPrimed() ? "Playing" : "Finished"; break;
        case StreamReader::Failed:     return "Can't open stream. Check the URL and that ffmpeg is installed.";
        default:                       return "Stopped";
    }

    const auto title = proc.getTitle();
    if (title.isNotEmpty())
        s << " - " << title;

    return s;
}

void NetRadioEditor::timerCallback()
{
    if (messageTicks > 0 && --messageTicks == 0)
        message.clear();

    statusLabel.setText (message.isNotEmpty() ? message : statusText(), juce::dontSendNotification);
    playButton.setButtonText (proc.isWanted() ? "Stop" : "Play");
}

void NetRadioEditor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff202428));
    g.setColour (juce::Colours::white);
    g.setFont (juce::FontOptions (18.0f, juce::Font::bold));
    g.drawText ("NetRadio", 12, 8, getWidth() - 24, 24, juce::Justification::centredLeft);
}

void NetRadioEditor::resized()
{
    auto area = getLocalBounds().reduced (12);
    area.removeFromTop (28);   // title

    auto row1 = area.removeFromTop (28);
    pasteButton.setBounds (row1.removeFromRight (70));
    row1.removeFromRight (8);
    nameBox.setBounds (row1.removeFromLeft (170));
    row1.removeFromLeft (8);
    urlBox.setBounds (row1);

    area.removeFromTop (8);
    auto row2 = area.removeFromTop (28);
    playButton.setBounds (row2.removeFromLeft (90));
    row2.removeFromLeft (10);
    statusLabel.setBounds (row2);

    area.removeFromTop (6);
    auto row3 = area.removeFromTop (24);
    volumeLabel.setBounds (row3.removeFromLeft (60));
    volumeSlider.setBounds (row3);

    area.removeFromTop (10);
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
