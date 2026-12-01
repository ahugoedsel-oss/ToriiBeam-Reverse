#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <complex>

namespace
{
constexpr double kSR = TORIIBEAMProcessor::kSR;
const juce::StringArray kParamIds { "reverb", "bars", "phone", "chorus", "drive", "tremolo", "edit", "vox", "loop" };

struct RenderParams { float k; int bars; bool phone, chorus, drive, tremolo, edit, vox; double bpm; };

// Pad sintetico por defecto (equivalente al del HTML)
juce::AudioBuffer<float> makeSynth()
{
    const int n = (int) kSR * 16;
    juce::AudioBuffer<float> b (2, n);
    const float notes[5] = { 110.f, 164.81f, 220.f, 261.63f, 329.63f };
    juce::Random rnd (7);
    for (int c = 0; c < 2; ++c)
    {
        auto* d = b.getWritePointer (c);
        const float det = c ? 1.004f : 0.996f;
        float ph[5]; for (auto& p : ph) p = rnd.nextFloat();
        float lp = 0.f;
        for (int i = 0; i < n; ++i)
        {
            float s = 0.f;
            for (int j = 0; j < 5; ++j)
            {
                ph[j] += notes[j] * det / (float) kSR;
                ph[j] -= std::floor (ph[j]);
                s += (2.f * ph[j] - 1.f) * (j ? .5f : .8f);
            }
            lp += (s - lp) * .06f;
            d[i] = lp * .35f * (.75f + .25f * std::sin ((float) i / (float) kSR * juce::MathConstants<float>::pi * .5f));
        }
    }
    return b;
}

juce::AudioBuffer<float> fitLoop (const juce::AudioBuffer<float>& src, int n)
{
    juce::AudioBuffer<float> o (2, n);
    const int sn = src.getNumSamples();
    for (int c = 0; c < 2; ++c)
    {
        const float* s = src.getReadPointer (juce::jmin (c, src.getNumChannels() - 1));
        float* d = o.getWritePointer (c);
        for (int i = 0; i < n; ++i) d[i] = s[i % sn];
    }
    return o;
}

// Convolucion por FFT (una sola FFT grande, solo se usa offline)
std::vector<float> fftConvolve (const float* x, int nx, const std::vector<float>& h)
{
    const int outLen = nx + (int) h.size() - 1;
    int order = 1;
    while ((1 << order) < outLen) ++order;
    const size_t N = (size_t) 1 << order;

    juce::dsp::FFT fft (order);
    std::vector<float> A (2 * N, 0.f), B (2 * N, 0.f);
    std::copy (x, x + nx, A.begin());
    std::copy (h.begin(), h.end(), B.begin());
    fft.performRealOnlyForwardTransform (A.data());
    fft.performRealOnlyForwardTransform (B.data());

    auto* a = reinterpret_cast<std::complex<float>*> (A.data());
    auto* b = reinterpret_cast<std::complex<float>*> (B.data());
    for (size_t i = 0; i < N; ++i) a[i] *= b[i];

    fft.performRealOnlyInverseTransform (A.data());
    A.resize ((size_t) outLen);
    return A;
}

std::vector<float> makeIR (int len, bool dark, juce::Random& rnd)
{
    std::vector<float> ir ((size_t) len);
    const float a = dark ? .25f : .7f;
    float lp = 0.f, energy = 0.f;
    for (int i = 0; i < len; ++i)
    {
        lp += ((rnd.nextFloat() * 2.f - 1.f) - lp) * a;
        ir[(size_t) i] = lp * std::pow (1.f - (float) i / (float) len, 3.5f);
        energy += ir[(size_t) i] * ir[(size_t) i];
    }
    const float g = 1.f / std::sqrt (juce::jmax (energy, 1e-9f));
    for (auto& v : ir) v *= g;
    return ir;
}

// Phone -> Drive -> Chorus -> Tremolo -> Reverb -> Reverse -> envolvente de subida
juce::AudioBuffer<float> renderOffline (const juce::AudioBuffer<float>& src, const RenderParams& p)
{
    const double barSec = 4.0 * 60.0 / p.bpm;
    const int n = (int) std::round (p.bars * barSec * kSR);
    auto dry = fitLoop (src, n);
    if (! p.edit) return dry;                              // modo RAW: audio original

    const float k = p.k;
    const int tail = (int) ((1.5f + k * 3.5f) * (float) kSR);
    const int len = n + tail;
    const float twoPi = juce::MathConstants<float>::twoPi;

    for (int c = 0; c < 2; ++c)
    {
        float* x = dry.getWritePointer (c);

        if (p.phone)                                       // Bandpass
        {
            juce::dsp::IIR::Filter<float> f;
            f.coefficients = juce::dsp::IIR::Coefficients<float>::makeBandPass (kSR, 1500.f, .7f);
            for (int i = 0; i < n; ++i) x[i] = f.processSample (x[i]) * 2.4f;
        }
        if (p.drive)                                       // WaveShaper tanh
            for (int i = 0; i < n; ++i)
                x[i] = std::tanh (3.f * juce::jlimit (-1.f, 1.f, x[i] * 4.f)) * .55f;

        if (p.chorus)                                      // Delay modulado (2 voces)
        {
            std::vector<float> in (x, x + n);
            auto rd = [&] (double pos) -> float
            {
                if (pos < 0.0) return 0.f;
                const int i0 = (int) pos; const float fr = (float) (pos - i0);
                const float a = in[(size_t) i0], b = (i0 + 1 < n) ? in[(size_t) i0 + 1] : 0.f;
                return a + (b - a) * fr;
            };
            for (int i = 0; i < n; ++i)
            {
                const double t = (double) i / kSR;
                const double d1 = .018 + .006 * std::sin (6.283185307 * .7 * t);
                const double d2 = .025 + .005 * std::sin (6.283185307 * 1.1 * t);
                x[i] = .6f * in[(size_t) i] + .5f * (rd (i - d1 * kSR) + rd (i - d2 * kSR));
            }
        }
        if (p.tremolo)                                     // Gain LFO
            for (int i = 0; i < n; ++i)
                x[i] *= .55f + .45f * std::sin (twoPi * 5.5f * (float) i / (float) kSR);
    }

    // Reverb: respuesta al impulso procedural + convolucion
    juce::AudioBuffer<float> out (2, len);
    out.clear();
    juce::Random rnd (1234);
    const float dryG = 1.f - .4f * k, wetG = .3f + .9f * k;
    for (int c = 0; c < 2; ++c)
    {
        auto ir  = makeIR (tail, p.vox, rnd);
        auto wet = fftConvolve (dry.getReadPointer (c), n, ir);
        float* o = out.getWritePointer (c);
        const float* d = dry.getReadPointer (c);
        for (int i = 0; i < len; ++i)
            o[i] = (i < n ? d[i] * dryG : 0.f) + (i < (int) wet.size() ? wet[(size_t) i] * wetG : 0.f);
    }

    // Reverse + envolvente de subida + normalizacion
    const float curve = .8f + k * 2.4f;
    float peak = 1e-6f;
    for (int c = 0; c < 2; ++c)
    {
        float* o = out.getWritePointer (c);
        std::reverse (o, o + len);
        for (int i = 0; i < len; ++i) o[i] *= std::pow ((float) i / (float) len, curve);
        for (int i = 0; i < 128; ++i) o[len - 1 - i] *= (float) i / 128.f;
        for (int i = 0; i < len; ++i) peak = juce::jmax (peak, std::abs (o[i]));
    }
    out.applyGain (.9f / peak);
    return out;
}

// WAV PCM 24-bit estereo
bool writeWav24 (const juce::File& f, const juce::AudioBuffer<float>& b)
{
    juce::FileOutputStream os (f);
    if (os.failedToOpen()) return false;
    os.setPosition (0); os.truncate();
    const int n = b.getNumSamples(), dataBytes = n * 2 * 3;
    os.write ("RIFF", 4); os.writeInt (36 + dataBytes);
    os.write ("WAVEfmt ", 8); os.writeInt (16);
    os.writeShort (1); os.writeShort (2);
    os.writeInt ((int) kSR); os.writeInt ((int) kSR * 6);
    os.writeShort (6); os.writeShort (24);
    os.write ("data", 4); os.writeInt (dataBytes);
    for (int i = 0; i < n; ++i)
        for (int c = 0; c < 2; ++c)
        {
            const int v = (int) (juce::jlimit (-1.f, 1.f, b.getSample (c, i)) * 8388607.f);
            os.writeByte ((char) (v & 0xff));
            os.writeByte ((char) ((v >> 8) & 0xff));
            os.writeByte ((char) ((v >> 16) & 0xff));
        }
    os.flush();
    return true;
}
} // namespace

//==============================================================================
juce::AudioProcessorValueTreeState::ParameterLayout TORIIBEAMProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { "reverb", 1 }, "Reverb / Riser", NormalisableRange<float> (0.f, 1.f, 0.001f), .6f));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { "bars", 1 }, "Reverse Bars", StringArray { "1", "2", "4", "8" }, 2));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "phone", 1 },   "Phone",   false));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "chorus", 1 },  "Chorus",  true));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "drive", 1 },   "Drive",   false));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "tremolo", 1 }, "Tremolo", false));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "edit", 1 },    "Edit (off = Raw)", true));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "vox", 1 },     "Vox (off = Inst)", true));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "loop", 1 },    "Loop", false));
    return l;
}

TORIIBEAMProcessor::TORIIBEAMProcessor()
    : AudioProcessor (BusesProperties()
                        .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                        .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "TORIIBEAM", createLayout())
{
    formats.registerBasicFormats();
    source = makeSynth();
    sourceName = "Sintetizador interno";
    loopParam = apvts.getRawParameterValue ("loop");
    for (auto& id : kParamIds) apvts.addParameterListener (id, this);

    renderThread = std::make_unique<RenderThread> (*this);
    renderThread->startThread();
    requestRender();
}

TORIIBEAMProcessor::~TORIIBEAMProcessor()
{
    for (auto& id : kParamIds) apvts.removeParameterListener (id, this);
    renderThread->stopThread (10000);
    if (wavDir != juce::File()) wavDir.deleteRecursively();
}

bool TORIIBEAMProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    return l.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
        && l.getMainInputChannelSet()  == l.getMainOutputChannelSet();
}

void TORIIBEAMProcessor::parameterChanged (const juce::String& id, float)
{
    if (id != "loop") requestRender();
}

void TORIIBEAMProcessor::requestRender()
{
    dirty = true;
    if (renderThread != nullptr) renderThread->notify();
}

void TORIIBEAMProcessor::setPlaying (bool b)
{
    if (b) resetPos = true;
    playing = b;
}

//==============================================================================
void TORIIBEAMProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
            if (auto bpm = pos->getBpm())
                hostBpm = juce::jlimit (60.0, 200.0, *bpm);

    if (! playing.load()) return;                          // sin LISTEN: pasa el audio de entrada

    const juce::SpinLock::ScopedTryLockType lock (bufLock);
    if (! lock.isLocked() || active == nullptr) return;

    const auto& r = *active;
    const int rn = r.getNumSamples();
    const double ratio = kSR / getSampleRate();
    const bool loopOn = loopParam != nullptr && loopParam->load() > .5f;
    if (resetPos.exchange (false)) playPos = 0.0;

    const int nCh = buffer.getNumChannels(), ns = buffer.getNumSamples();
    for (int i = 0; i < ns; ++i)
    {
        if (playPos >= rn - 1)
        {
            if (loopOn) playPos = std::fmod (playPos, (double) (rn - 1));
            else { playing = false; buffer.clear (i, ns - i); playPos = 0.0; break; }
        }
        const int i0 = (int) playPos;
        const float fr = (float) (playPos - i0);
        for (int c = 0; c < nCh; ++c)
        {
            const float* s = r.getReadPointer (juce::jmin (c, 1));
            buffer.getWritePointer (c)[i] = s[i0] + (s[i0 + 1] - s[i0]) * fr;
        }
        playPos += ratio;
    }
    uiPos = (float) (playPos / (double) rn);
}

//==============================================================================
// Carga de audio
bool TORIIBEAMProcessor::setSourceFromReader (juce::AudioFormatReader& r, const juce::String& name)
{
    const juce::int64 maxFrames = (juce::int64) (r.sampleRate * 60.0);
    const int n = (int) juce::jmin (r.lengthInSamples, maxFrames);
    if (n < 2) return false;

    juce::AudioBuffer<float> tmp (2, n);
    r.read (&tmp, 0, n, 0, true, true);

    juce::AudioBuffer<float> out;
    if (std::abs (r.sampleRate - kSR) > 0.5)
    {
        const double ratio = r.sampleRate / kSR;
        const int on = (int) ((double) n / ratio);
        out.setSize (2, on);
        for (int c = 0; c < 2; ++c)
        {
            juce::LagrangeInterpolator li;
            li.process (ratio, tmp.getReadPointer (c), out.getWritePointer (c), on);
        }
    }
    else out = std::move (tmp);

    setSource (std::move (out), name);
    return true;
}

void TORIIBEAMProcessor::setSource (juce::AudioBuffer<float>&& b, const juce::String& name)
{
    { const juce::ScopedLock sl (srcLock); source = std::move (b); sourceName = name; }
    requestRender();
}

bool TORIIBEAMProcessor::loadAudioFile (const juce::File& f)
{
    std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (f));
    return r != nullptr && setSourceFromReader (*r, f.getFileName());
}

bool TORIIBEAMProcessor::loadAudioData (const void* data, size_t size, const juce::String& name)
{
    std::unique_ptr<juce::AudioFormatReader> r (
        formats.createReaderFor (std::make_unique<juce::MemoryInputStream> (data, size, false)));
    return r != nullptr && setSourceFromReader (*r, name);
}

void TORIIBEAMProcessor::useInternalSynth() { setSource (makeSynth(), "Sintetizador interno"); }

//==============================================================================
// Render offline (hilo propio): audio -> efectos -> reverb -> reverse -> WAV
void TORIIBEAMProcessor::renderNow()
{
    { const juce::ScopedLock sl (infoLock); status = juce::String::fromUTF8 ("Renderizando\xe2\x80\xa6"); }

    juce::AudioBuffer<float> src; juce::String name;
    { const juce::ScopedLock sl (srcLock); src = source; name = sourceName; }
    if (src.getNumSamples() < 2) return;

    auto raw = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
    RenderParams p;
    p.k = raw ("reverb");
    p.bars = 1 << (int) raw ("bars");
    p.phone = raw ("phone") > .5f;  p.chorus = raw ("chorus") > .5f;
    p.drive = raw ("drive") > .5f;  p.tremolo = raw ("tremolo") > .5f;
    p.edit = raw ("edit") > .5f;    p.vox = raw ("vox") > .5f;
    p.bpm = hostBpm.load();

    auto result = renderOffline (src, p);
    const int len = result.getNumSamples();

    // picos para el visualizador
    juce::Array<float> pk;
    const int N = 170, step = juce::jmax (1, len / N);
    for (int i = 0; i < N; ++i)
    {
        float m = 0.f;
        for (int j = 0; j < step; j += 8)
            m = juce::jmax (m, std::abs (result.getSample (0, juce::jmin (len - 1, i * step + j))));
        pk.add (m);
    }

    // WAV temporal (carpeta unica por render: no pisa un arrastre en curso)
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getChildFile ("TORIIBEAM").getChildFile (juce::String (juce::Time::currentTimeMillis()));
    dir.createDirectory();
    const auto file = dir.getChildFile (juce::String (p.edit ? "TORIIBEAM_" : "TORIIBEAM_raw_") + juce::String (p.bars) + "bars.wav");
    const bool ok = writeWav24 (file, result);

    auto fresh = std::make_unique<juce::AudioBuffer<float>> (std::move (result));
    std::unique_ptr<juce::AudioBuffer<float>> old;
    { const juce::SpinLock::ScopedLockType sl (bufLock); old = std::move (active); active = std::move (fresh); }
    resetPos = true;
    old.reset();

    juce::File oldDir;
    {
        const juce::ScopedLock sl (infoLock);
        peaks = pk;
        oldDir = wavDir;
        wavDir = ok ? dir : juce::File();
        wavFile = ok ? file : juce::File();
        status = name + " \xc2\xb7 " + juce::String ((double) len / kSR, 1) + " s";
    }
    if (oldDir != juce::File()) oldDir.deleteRecursively();
    ++renderVersion;
}

juce::Array<float> TORIIBEAMProcessor::getPeaks() const  { const juce::ScopedLock sl (infoLock); return peaks; }
juce::String TORIIBEAMProcessor::getStatus() const       { const juce::ScopedLock sl (infoLock); return status; }
juce::File   TORIIBEAMProcessor::getCurrentWav() const   { const juce::ScopedLock sl (infoLock); return wavFile; }

//==============================================================================
void TORIIBEAMProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    if (auto xml = apvts.copyState().createXml()) copyXmlToBinary (*xml, dest);
}

void TORIIBEAMProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessorEditor* TORIIBEAMProcessor::createEditor() { return new TORIIBEAMEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TORIIBEAMProcessor(); }