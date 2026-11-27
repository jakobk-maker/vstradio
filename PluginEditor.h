#pragma once

#include "PluginProcessor.h"

class NetRadioEditor : public juce::AudioProcessorEditor,
                       private juce::Timer
{
public:
    explicit NetRadioEditor (NetRadioProcessor&);
    ~NetRadioEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void startFromBox();
    juce::String statusText() const;

    NetRadioProcessor& proc;

    juce::TextEditor urlBox;
    juce::TextButton pasteButton { "Paste" };
    juce::TextButton playButton { "Play" };
    juce::Label statusLabel;
    juce::Label volumeLabel;
    juce::Slider volumeSlider;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> volumeAttachment;

    juce::String message;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NetRadioEditor)
};
