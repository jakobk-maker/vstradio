#pragma once

#include "PluginProcessor.h"

// Simple list model: shows Entry::name for each row.
class EntryListModel : public juce::ListBoxModel
{
public:
    juce::Array<Entry> items;
    std::function<void (int)> onSelect;
    std::function<void (int)> onDoubleClick;

    int getNumRows() override { return items.size(); }

    void paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (! juce::isPositiveAndBelow (row, items.size()))
            return;

        if (selected)
            g.fillAll (juce::Colour (0xff3a5a80));

        g.setColour (juce::Colours::white);
        g.setFont (14.0f);
        g.drawText (items.getReference (row).name, 8, 0, width - 12, height,
                    juce::Justification::centredLeft, true);
    }

    void selectedRowsChanged (int lastRowSelected) override
    {
        if (onSelect && lastRowSelected >= 0)
            onSelect (lastRowSelected);
    }

    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override
    {
        if (onDoubleClick && juce::isPositiveAndBelow (row, items.size()))
            onDoubleClick (row);
    }
};

//==============================================================================
// The controls for one deck.
class DeckPanel : public juce::Component,
                  public juce::FileDragAndDropTarget
{
public:
    DeckPanel (NetRadioProcessor& p, int deckIndex);

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;

    bool isInterestedInFileDrag (const juce::StringArray&) override { return true; }
    void filesDropped (const juce::StringArray& files, int x, int y) override;

    void refresh();
    void setSelected (bool shouldBeSelected);

    std::function<void (int)> onSelected;

private:
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;

    juce::String statusText() const;
    static juce::String formatTime (double seconds);

    NetRadioProcessor& proc;
    const int index;
    bool selected = false;

    juce::TextButton selectButton;
    juce::Label infoLabel, volLabel, speedLabel;
    juce::TextButton playStopButton { "Stop" };
    juce::ToggleButton muteButton { "Mute" };
    juce::ToggleButton keepPitchButton { "Keep pitch" };
    juce::Slider volumeSlider, speedSlider;

    // declared after the controls so they are destroyed first
    std::unique_ptr<SliderAttachment> volumeAttachment, speedAttachment;
    std::unique_ptr<ButtonAttachment> muteAttachment, keepAttachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DeckPanel)
};

//==============================================================================
class NetRadioEditor : public juce::AudioProcessorEditor,
                       private juce::Timer
{
public:
    explicit NetRadioEditor (NetRadioProcessor&);
    ~NetRadioEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    enum class Page { stations, podcasts };

    void timerCallback() override;
    void setPage (Page);
    void setTargetDeck (int index);
    void refreshLists();
    void showMessage (const juce::String& text);
    void playOnTarget();
    void playEntry (const Entry& entry, bool live);
    void browseForFile();
    void saveEntry (juce::Array<Entry>& list);
    void removeSelected (juce::Array<Entry>& list, juce::ListBox& box);
    void fetchEpisodes (const juce::String& feedUrl);
    static bool isHttpUrl (const juce::String& s);
    static juce::File resolveLocalPath (const juce::String& s);

    NetRadioProcessor& proc;
    Page page = Page::stations;
    int targetDeck = 0;

    // Source row
    juce::TextEditor nameBox, urlBox;
    juce::TextButton pasteButton { "Paste" };
    juce::TextButton browseButton { "Browse file..." };
    juce::TextButton playButton { "Play on channel 1" };
    juce::ToggleButton liveToggle { "Live stream" };
    juce::Label statusLabel;
    juce::Label masterLabel;
    juce::Slider masterSlider;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> masterAttachment;
    std::unique_ptr<juce::FileChooser> chooser;

    // Decks
    juce::OwnedArray<DeckPanel> panels;

    // Page selector
    juce::TextButton stationsTab { "Stations" };
    juce::TextButton podcastsTab { "Podcasts" };

    // Stations page
    EntryListModel stationModel;
    juce::ListBox stationList;
    juce::TextButton saveStationButton { "Save as station" };
    juce::TextButton removeStationButton { "Remove" };

    // Podcasts page
    EntryListModel podcastModel;
    EntryListModel episodeModel;
    juce::ListBox podcastList;
    juce::ListBox episodeList;
    juce::TextButton savePodcastButton { "Save as podcast" };
    juce::TextButton removePodcastButton { "Remove" };
    juce::TextButton loadFeedButton { "Load feed" };
    juce::Label episodeStatus;

    FeedFetcher fetcher;
    int fetchId = 0;

    juce::String message;
    int messageTicks = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NetRadioEditor)
};
