#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>

class TORIIBEAMProcessor : public juce::AudioProcessor,
                           private juce::AudioProcessorValueTreeState::Listener
{
public:
    static constexpr double kSR = 44100.0;   // sample rate interno de render / WAV exportado

    TORIIBEAMProcessor();
    ~TORIIBEAMProcessor() override;

    // --- AudioProcessor ---
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "TORIIBEAM"; }
    bool acceptsMidi() const override  { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // --- API usada por el editor ---
    bool loadAudioFile (const juce::File&);
    bool loadAudioData (const void* data, size_t size, const juce::String& name);
    void useInternalSynth();

    void  setPlaying (bool);
    bool  isPlaying() const        { return playing.load(); }
    float getPlayPosition() const  { return uiPos.load(); }

    void requestRender();
    int  getRenderVersion() const  { return renderVersion.load(); }
    juce::Array<float> getPeaks() const;
    juce::String       getStatus() const;
    juce::File         getCurrentWav() const;

    juce::AudioProcessorValueTreeState apvts;

private:
    struct RenderThread : public juce::Thread
    {
        explicit RenderThread (TORIIBEAMProcessor& o) : juce::Thread ("TORIIBEAM render"), owner (o) {}
        void run() override
        {
            while (! threadShouldExit())
            {
                wait (-1);
                while (! threadShouldExit())
                {
                    owner.dirty = false;
                    wait (150);                       // debounce
                    if (owner.dirty.load()) continue;
                    owner.renderNow();
                    if (! owner.dirty.load()) break;
                }
            }
        }
        TORIIBEAMProcessor& owner;
    };

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void parameterChanged (const juce::String& id, float) override;
    bool setSourceFromReader (juce::AudioFormatReader&, const juce::String& name);
    void setSource (juce::AudioBuffer<float>&&, const juce::String& name);
    void renderNow();

    juce::AudioFormatManager formats;

    juce::CriticalSection srcLock;
    juce::AudioBuffer<float> source;
    juce::String sourceName;

    juce::SpinLock bufLock;                              // protege 'active' (swap rapido)
    std::unique_ptr<juce::AudioBuffer<float>> active;

    mutable juce::CriticalSection infoLock;
    juce::Array<float> peaks;
    juce::String status;
    juce::File wavFile, wavDir;

    std::atomic<int>    renderVersion { 0 };
    std::atomic<bool>   playing { false }, resetPos { false }, dirty { false };
    std::atomic<float>  uiPos { 0.f };
    std::atomic<double> hostBpm { 120.0 };
    std::atomic<float>* loopParam = nullptr;
    double playPos = 0.0;

    std::unique_ptr<RenderThread> renderThread;          // ultimo: se destruye primero

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TORIIBEAMProcessor)
};