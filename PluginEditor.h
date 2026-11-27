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
    void refreshLists();
    void showMessage (const juce::String& text);
    void playUrl (const juce::String& url, const juce::String& title, bool live);
    void startFromBox();
    void saveEntry (juce::Array<Entry>& list);
    void removeSelected (juce::Array<Entry>& list, juce::ListBox& box);
    void fetchEpisodes (const juce::String& feedUrl);
    juce::String statusText() const;
    static bool isHttpUrl (const juce::String& s);

    NetRadioProcessor& proc;
    Page page = Page::stations;

    // Top controls
    juce::TextEditor nameBox, urlBox;
    juce::TextButton pasteButton { "Paste" };
    juce::TextButton playButton { "Play" };
    juce::Label statusLabel;
    juce::Label volumeLabel;
    juce::Slider volumeSlider;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> volumeAttachment;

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
