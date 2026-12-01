#pragma once
#include "PluginProcessor.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <array>

class TORIIBEAMEditor : public juce::AudioProcessorEditor,
                        public juce::DragAndDropContainer,
                        public juce::FileDragAndDropTarget,
                        private juce::Timer
{
public:
    explicit TORIIBEAMEditor (TORIIBEAMProcessor&);
    ~TORIIBEAMEditor() override;

    void resized() override;

    // Drop de audio sobre el editor
    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

private:
    // WebBrowserComponent que avisa al terminar de cargar y bloquea navegaciones a file://
    class Web : public juce::WebBrowserComponent
    {
    public:
        explicit Web (const Options& o) : juce::WebBrowserComponent (o) {}
        bool pageAboutToLoad (const juce::String& url) override { return ! url.startsWithIgnoreCase ("file:"); }
        void pageFinishedLoading (const juce::String&) override { if (onLoaded) onLoaded(); }
        std::function<void()> onLoaded;
    };

    juce::WebBrowserComponent::Options makeOptions();
    void timerCallback() override;

    std::array<float, 9> readParams() const;
    void onState (const juce::var&);
    void onLoadAudio (const juce::var&);
    void chooseFile();
    void saveWav();
    void startDrag();
    void push (const juce::String& js) { webView.evaluateJavascript (js); }

    TORIIBEAMProcessor& proc;
    Web webView;
    std::unique_ptr<juce::FileChooser> chooser;

    bool uiReady = false;
    std::array<float, 9> lastSent {};
    int lastVersion = -1, lastPlaying = -1;
    float lastPos = -1.f;
    juce::String lastStatus;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TORIIBEAMEditor)
};