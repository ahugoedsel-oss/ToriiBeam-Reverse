#include "PluginEditor.h"
#include <BinaryData.h>

namespace
{
const juce::StringArray kAudioExt { ".wav", ".mp3", ".ogg", ".aif", ".aiff", ".flac" };

// Puente inyectado en el index.html (no hay que modificar el HTML).
// - Apaga el Web Audio del HTML: el audio lo calcula C++.
// - Envia los cambios de UI a C++ y recibe estado, onda y posicion de reproduccion.
const char* bridgeScript = R"JS(
(function () {
  if (window.__tb) return;
  const em = (n, p) => { try { window.__JUCE__.backend.emitEvent(n, p || {}); } catch (e) { console.log(e); } };
  let playing = false, peaks = [], prog = -1, deb = 0;

  try { clearTimeout(timer); } catch (e) {}
  render = async function () {};
  play = function () {};
  stop = function () {};

  const send = () => em('state', {
    k: S.k, bars: S.bars, phone: S.fx.phone, chorus: S.fx.chorus, drive: S.fx.drive,
    tremolo: S.fx.tremolo, edit: S.mode === 'edit' ? 1 : 0, vox: S.vox ? 1 : 0, loop: S.loop ? 1 : 0 });
  sched = function () { clearTimeout(deb); deb = setTimeout(send, 40); };
  $('loop').addEventListener('click', () => setTimeout(send, 0));

  const ui0 = ui;
  ui = function () {
    ui0();
    const b = $('listen');
    b.innerHTML = playing ? '\u25A0 STOP' : '\u25B6 LISTEN';
    b.classList.toggle('on', playing);
  };

  draw = function () {
    const dpr = window.devicePixelRatio || 1, W = cv.clientWidth, H = cv.clientHeight;
    if (cv.width !== W * dpr) { cv.width = W * dpr; cv.height = H * dpr; }
    g.setTransform(dpr, 0, 0, dpr, 0, 0); g.clearRect(0, 0, W, H);
    const N = peaks.length; if (!N) return;
    const bw = W * .7 / N, x0 = W * .15;
    g.shadowColor = '#00d2ff'; g.shadowBlur = 10;
    for (let i = 0; i < N; i++) {
      const h = Math.max(1, peaks[i] * H * .95);
      g.fillStyle = (i / N < prog) ? '#d8fbff' : '#00d2ff';
      g.fillRect(x0 + i * bw, H / 2 - h / 2, Math.max(1, bw * .55), h);
    }
    g.shadowBlur = 0;
    if (prog >= 0) { g.fillStyle = '#fff'; g.fillRect(x0 + prog * N * bw, 4, 1.5, H - 8); }
  };

  $('listen').onclick = () => em('listen', { on: !playing });
  $('load').onclick = () => em('chooseFile');
  $('mLoad').onclick = () => em('chooseFile');
  $('mDl').onclick = () => em('saveWav');
  $('dragbtn').ondblclick = () => em('saveWav');
  $('mSynth').onclick = () => em('useSynth');

  loadFile = async function (f) {
    if (!f) return;
    if (f.size > 40e6) { $('st').textContent = 'Archivo demasiado grande (max. 40 MB)'; return; }
    $('st').textContent = 'Enviando ' + f.name + '...';
    const buf = new Uint8Array(await f.arrayBuffer());
    let s = ''; const CH = 0x8000;
    for (let i = 0; i < buf.length; i += CH) s += String.fromCharCode.apply(null, buf.subarray(i, i + CH));
    em('loadAudio', { name: f.name, data: btoa(s) });
  };

  // Arrastre hacia el DAW: se cancela el drag HTML y lo hace JUCE de forma nativa
  window.addEventListener('dragstart', function (e) {
    if (e.target && e.target.closest && e.target.closest('#wavebox,#dragbtn')) {
      e.preventDefault(); e.stopImmediatePropagation(); em('dragOut');
    }
  }, true);

  window.__tb = {
    peaks: a => { peaks = a; draw(); },
    pos: (p, pl) => { const was = playing; playing = pl; prog = pl ? p : -1; if (pl !== was) ui(); if (pl || pl !== was) draw(); },
    status: s => { $('st').textContent = s; },
    state: o => {
      S.k = o.k; S.bars = o.bars;
      S.fx.phone = o.phone; S.fx.chorus = o.chorus; S.fx.drive = o.drive; S.fx.tremolo = o.tremolo;
      S.mode = o.edit ? 'edit' : 'raw'; S.vox = o.vox; S.loop = !!o.loop;
      ui();
    }
  };
  ui();
})();
)JS";
} // namespace

//==============================================================================
juce::WebBrowserComponent::Options TORIIBEAMEditor::makeOptions()
{
    using O = juce::WebBrowserComponent::Options;
    return O{}
        .withNativeIntegrationEnabled()
        .withKeepPageLoadedWhenBrowserIsHidden()
        .withResourceProvider ([] (const juce::String& url) -> std::optional<juce::WebBrowserComponent::Resource>
        {
            if (url == "/" || url == "/index.html")
            {
                const auto* b = reinterpret_cast<const std::byte*> (BinaryData::index_html);
                return juce::WebBrowserComponent::Resource {
                    std::vector<std::byte> (b, b + BinaryData::index_htmlSize), juce::String ("text/html") };
            }
            return std::nullopt;
        })
        .withEventListener ("state",      [this] (const juce::var& v) { onState (v); })
        .withEventListener ("listen",     [this] (const juce::var& v) { proc.setPlaying ((bool) v.getProperty ("on", false)); })
        .withEventListener ("chooseFile", [this] (const juce::var&)   { chooseFile(); })
        .withEventListener ("loadAudio",  [this] (const juce::var& v) { onLoadAudio (v); })
        .withEventListener ("dragOut",    [this] (const juce::var&)   { startDrag(); })
        .withEventListener ("saveWav",    [this] (const juce::var&)   { saveWav(); })
        .withEventListener ("useSynth",   [this] (const juce::var&)   { proc.useInternalSynth(); });
}

TORIIBEAMEditor::TORIIBEAMEditor (TORIIBEAMProcessor& p)
    : AudioProcessorEditor (&p), proc (p), webView (makeOptions())
{
    webView.onLoaded = [this]
    {
        webView.evaluateJavascript (bridgeScript);
        uiReady = true;
        lastSent.fill (-1.f);          // fuerza reenvio de estado, onda y estado de texto
        lastVersion = -1; lastPlaying = -1; lastStatus = {};
    };

    addAndMakeVisible (webView);
    webView.goToURL (juce::WebBrowserComponent::getResourceProviderRoot());

    setResizable (false, false);
    setSize (720, 640);                // debe coincidir con el contenedor #plug del HTML
    startTimerHz (30);
}

TORIIBEAMEditor::~TORIIBEAMEditor() { stopTimer(); }

void TORIIBEAMEditor::resized() { webView.setBounds (getLocalBounds()); }

//==============================================================================
std::array<float, 9> TORIIBEAMEditor::readParams() const
{
    auto r = [this] (const char* id) { return proc.apvts.getRawParameterValue (id)->load(); };
    return { r ("reverb"), (float) (1 << (int) r ("bars")), r ("phone"), r ("chorus"), r ("drive"),
             r ("tremolo"), r ("edit"), r ("vox"), r ("loop") };
}

void TORIIBEAMEditor::timerCallback()
{
    if (! uiReady) return;

    const auto cur = readParams();
    if (cur != lastSent)
    {
        lastSent = cur;
        push ("window.__tb&&__tb.state({k:" + juce::String (cur[0], 3) + ",bars:" + juce::String ((int) cur[1])
              + ",phone:" + juce::String ((int) cur[2]) + ",chorus:" + juce::String ((int) cur[3])
              + ",drive:" + juce::String ((int) cur[4]) + ",tremolo:" + juce::String ((int) cur[5])
              + ",edit:" + juce::String ((int) cur[6]) + ",vox:" + juce::String ((int) cur[7])
              + ",loop:" + juce::String ((int) cur[8]) + "})");
    }

    const int ver = proc.getRenderVersion();
    if (ver != lastVersion)
    {
        lastVersion = ver;
        juce::StringArray items;
        for (auto v : proc.getPeaks()) items.add (juce::String (v, 3));
        push ("window.__tb&&__tb.peaks([" + items.joinIntoString (",") + "])");
    }

    const auto st = proc.getStatus();
    if (st != lastStatus)
    {
        lastStatus = st;
        push ("window.__tb&&__tb.status(" + juce::JSON::toString (juce::var (st), true) + ")");
    }

    const bool pl = proc.isPlaying();
    const float pos = proc.getPlayPosition();
    if ((int) pl != lastPlaying || (pl && std::abs (pos - lastPos) > .001f))
    {
        lastPlaying = (int) pl; lastPos = pos;
        push ("window.__tb&&__tb.pos(" + juce::String (pos, 4) + "," + (pl ? "true" : "false") + ")");
    }
}

//==============================================================================
// UI -> parametros (APVTS)
void TORIIBEAMEditor::onState (const juce::var& v)
{
    auto setP = [this] (const char* id, float plain)
    {
        if (auto* p = proc.apvts.getParameter (id))
        {
            const float n = p->convertTo0to1 (plain);
            if (std::abs (p->getValue() - n) > 1e-4f)
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost (n);
                p->endChangeGesture();
            }
        }
    };
    auto num = [&v] (const char* id, double def) { return (float) (double) v.getProperty (id, def); };

    setP ("reverb",  num ("k", .6));
    const int bars = (int) num ("bars", 4);
    setP ("bars",    bars == 1 ? 0.f : bars == 2 ? 1.f : bars == 4 ? 2.f : 3.f);
    setP ("phone",   num ("phone", 0));
    setP ("chorus",  num ("chorus", 0));
    setP ("drive",   num ("drive", 0));
    setP ("tremolo", num ("tremolo", 0));
    setP ("edit",    num ("edit", 1));
    setP ("vox",     num ("vox", 1));
    setP ("loop",    num ("loop", 0));

    lastSent = readParams();           // evita eco hacia la UI
}

//==============================================================================
// Carga de audio
void TORIIBEAMEditor::onLoadAudio (const juce::var& v)
{
    juce::MemoryOutputStream mos;
    if (! juce::Base64::convertFromBase64 (mos, v.getProperty ("data", {}).toString())) return;
    proc.loadAudioData (mos.getData(), mos.getDataSize(), v.getProperty ("name", "audio").toString());
}

void TORIIBEAMEditor::chooseFile()
{
    chooser = std::make_unique<juce::FileChooser> ("Cargar audio", juce::File(),
                                                   "*.wav;*.mp3;*.ogg;*.aif;*.aiff;*.flac");
    juce::Component::SafePointer<TORIIBEAMEditor> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              const auto f = fc.getResult();
                              if (f.existsAsFile()) safe->proc.loadAudioFile (f);
                          });
}

bool TORIIBEAMEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files)
        if (kAudioExt.contains (juce::File (f).getFileExtension().toLowerCase())) return true;
    return false;
}

void TORIIBEAMEditor::filesDropped (const juce::StringArray& files, int, int)
{
    for (auto& f : files)
        if (kAudioExt.contains (juce::File (f).getFileExtension().toLowerCase()))
        {
            proc.loadAudioFile (juce::File (f));
            break;
        }
}

//==============================================================================
// Exportacion: arrastre nativo del WAV procesado hacia el DAW / Finder
void TORIIBEAMEditor::startDrag()
{
    const auto wav = proc.getCurrentWav();
    if (! wav.existsAsFile()) return;
    juce::DragAndDropContainer::performExternalDragDropOfFiles ({ wav.getFullPathName() }, false, this);
}

// Alternativa por si el DAW no acepta el arrastre: guardar el WAV con dialogo
void TORIIBEAMEditor::saveWav()
{
    const auto wav = proc.getCurrentWav();
    if (! wav.existsAsFile()) return;

    chooser = std::make_unique<juce::FileChooser> ("Guardar WAV",
        juce::File::getSpecialLocation (juce::File::userDesktopDirectory).getChildFile (wav.getFileName()), "*.wav");
    juce::Component::SafePointer<TORIIBEAMEditor> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [safe, wav] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              auto dest = fc.getResult();
                              if (dest == juce::File()) return;
                              dest = dest.withFileExtension ("wav");
                              dest.deleteFile();
                              wav.copyFileTo (dest);
                          });
}