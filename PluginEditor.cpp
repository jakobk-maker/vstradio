#include "PluginEditor.h"

NetRadioEditor::NetRadioEditor (NetRadioProcessor& p)
    : juce::AudioProcessorEditor (&p), proc (p)
{
    urlBox.setMultiLine (false);
    urlBox.setReturnKeyStartsNewLine (false);
    urlBox.setTextToShowWhenEmpty ("Paste a stream URL (http:// or https://)", juce::Colours::grey);
    urlBox.setText (proc.getUrl(), false);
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

    setSize (480, 170);
    timerCallback();
    startTimerHz (4);
}

NetRadioEditor::~NetRadioEditor()
{
    stopTimer();
}

void NetRadioEditor::startFromBox()
{
    const auto text = urlBox.getText().trim();

    if (! (text.startsWithIgnoreCase ("http://") || text.startsWithIgnoreCase ("https://")))
    {
        message = "URL must start with http:// or https://";
        return;
    }

    message.clear();
    proc.startStream (text);
}

juce::String NetRadioEditor::statusText() const
{
    if (! proc.isWanted())
        return "Stopped";

    switch (proc.getReaderState())
    {
        case StreamReader::Connecting: return "Connecting...";
        case StreamReader::Receiving:  return proc.isPrimed() ? "Playing" : "Buffering...";
        case StreamReader::Retrying:   return "Stream ended, reconnecting...";
        case StreamReader::Failed:     return "Can't open stream. Check the URL and that ffmpeg is installed.";
        default:                       return "Stopped";
    }
}

void NetRadioEditor::timerCallback()
{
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
    urlBox.setBounds (row1);

    area.removeFromTop (10);
    auto row2 = area.removeFromTop (28);
    playButton.setBounds (row2.removeFromLeft (90));
    row2.removeFromLeft (10);
    statusLabel.setBounds (row2);

    area.removeFromTop (10);
    auto row3 = area.removeFromTop (24);
    volumeLabel.setBounds (row3.removeFromLeft (60));
    volumeSlider.setBounds (row3);
}
