// BoxFX - voice & mix toolbox (VST3, JUCE 8)
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
using namespace juce;
using APVTS = AudioProcessorValueTreeState;

// ---------- parameters (one table drives DSP + UI) ----------
enum { Drive, Tele, Robot, RobotHz, Crush, Water, WaterRate, Trem, TremRate, TremShape,
       EqLow, EqMid, EqMidF, EqHigh, Rev, RevTime, Tape, TapeTime,
       DlyMix, DlyTime, DlySync, DlyDiv, DlyFb, DlyTone, DlyPing,
       RvSize, RvDamp, RvMix, Out, N };

struct Param { const char *id, *name, *group; float mn, mx, def; int kind; const char* choices; float skew; };
// kind: 0 knob, 1 toggle, 2 choice
static const Param table[N] = {
 {"drive","Drive","VOICE",0,1,0,0,"",1}, {"tele","Telephone","VOICE",0,1,0,0,"",1},
 {"robot","Robot","VOICE",0,1,0,0,"",1}, {"robotHz","Robot Hz","VOICE",20,1000,150,0,"",0.4f},
 {"crush","Lo-Fi","VOICE",0,1,0,0,"",1},
 {"water","Underwater","UNDERWATER",0,1,0,0,"",1}, {"waterRate","Wobble Hz","UNDERWATER",0.1f,6,0.6f,0,"",0.5f},
 {"trem","Depth","TREMOLATOR",0,1,0,0,"",1}, {"tremRate","Rate Hz","TREMOLATOR",0.5f,25,5,0,"",0.5f},
 {"tremShape","Sine>Square","TREMOLATOR",0,1,0,0,"",1},
 {"eqLow","Low dB","EQ",-15,15,0,0,"",1}, {"eqMid","Mid dB","EQ",-15,15,0,0,"",1},
 {"eqMidF","Mid Hz","EQ",200,5000,1000,0,"",0.5f}, {"eqHigh","High dB","EQ",-15,15,0,0,"",1},
 {"rev","Reverse","REVERSE",0,1,0,0,"",1}, {"revTime","Length ms","REVERSE",80,2000,500,0,"",0.6f},
 {"tape","TAPE STOP","TAPE STOP",0,1,0,1,"",1}, {"tapeTime","Time ms","TAPE STOP",80,3000,700,0,"",0.5f},
 {"dlyMix","Mix","DELAY",0,1,0,0,"",1}, {"dlyTime","Time ms","DELAY",20,1500,375,0,"",0.5f},
 {"dlySync","Sync","DELAY",0,1,1,1,"",1}, {"dlyDiv","Note","DELAY",0,5,3,2,"1/16|1/8|1/8 dot|1/4|1/4 dot|1/2",1},
 {"dlyFb","Feedback","DELAY",0,0.95f,0.45f,0,"",1}, {"dlyTone","Tone Hz","DELAY",500,16000,5000,0,"",0.4f},
 {"dlyPing","Ping-Pong","DELAY",0,1,1,1,"",1},
 {"rvSize","Size","REVERB",0,1,0.6f,0,"",1}, {"rvDamp","Damp","REVERB",0,1,0.5f,0,"",1},
 {"rvMix","Mix","REVERB",0,1,0,0,"",1},
 {"out","Output dB","OUT",-24,12,0,0,"",1} };

// ---------- small DSP helpers ----------
struct Ring {
  std::vector<float> b; int w = 0;
  void init(int n) { b.assign((size_t) n, 0.f); w = 0; }
  void push(float x) { b[(size_t) w] = x; if (++w >= (int) b.size()) w = 0; }
  float read(double d) const {            // d samples back, d>=1
    int n = (int) b.size(); d = jlimit(1.0, (double) n - 2.0, d);
    double p = (double) w - d; if (p < 0) p += n;
    int i = (int) p, j = i + 1 >= n ? 0 : i + 1; float f = (float) (p - i);
    return b[(size_t) i] * (1.f - f) + b[(size_t) j] * f; }
};
struct Bq {   // RBJ biquad. type: 0 LP 1 HP 2 peak 3 lowshelf 4 highshelf
  float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
  float process(float x) { float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
  void set(int type, double fs, double f, double q, double g) {
    f = jlimit(20.0, fs * 0.45, f); double w = MathConstants<double>::twoPi * f / fs, cw = std::cos(w), sw = std::sin(w);
    double al = sw / (2 * q), A = std::pow(10.0, g / 40.0), r0, r1, r2, a0, c1, c2;
    if (type == 0)      { r0 = (1 - cw) / 2; r1 = 1 - cw; r2 = r0; a0 = 1 + al; c1 = -2 * cw; c2 = 1 - al; }
    else if (type == 1) { r0 = (1 + cw) / 2; r1 = -(1 + cw); r2 = r0; a0 = 1 + al; c1 = -2 * cw; c2 = 1 - al; }
    else if (type == 2) { r0 = 1 + al * A; r1 = -2 * cw; r2 = 1 - al * A; a0 = 1 + al / A; c1 = -2 * cw; c2 = 1 - al / A; }
    else { double be = 2 * std::sqrt(A) * (sw / 2 * 1.41421356);
      if (type == 3) { r0 = A * ((A + 1) - (A - 1) * cw + be); r1 = 2 * A * ((A - 1) - (A + 1) * cw); r2 = A * ((A + 1) - (A - 1) * cw - be);
                       a0 = (A + 1) + (A - 1) * cw + be; c1 = -2 * ((A - 1) + (A + 1) * cw); c2 = (A + 1) + (A - 1) * cw - be; }
      else           { r0 = A * ((A + 1) + (A - 1) * cw + be); r1 = -2 * A * ((A - 1) + (A + 1) * cw); r2 = A * ((A + 1) + (A - 1) * cw - be);
                       a0 = (A + 1) - (A - 1) * cw + be; c1 = 2 * ((A - 1) - (A + 1) * cw); c2 = (A + 1) - (A - 1) * cw - be; } }
    b0 = (float) (r0 / a0); b1 = (float) (r1 / a0); b2 = (float) (r2 / a0); a1 = (float) (c1 / a0); a2 = (float) (c2 / a0); }
};

// ---------- processor ----------
class BoxProc : public AudioProcessor {
public:
  BoxProc() : AudioProcessor(BusesProperties().withInput("In", AudioChannelSet::stereo(), true)
                                              .withOutput("Out", AudioChannelSet::stereo(), true)),
              apvts(*this, nullptr, "STATE", layout()) {
    for (int i = 0; i < N; ++i) raw[i] = apvts.getRawParameterValue(table[i].id); }

  static APVTS::ParameterLayout layout() {
    APVTS::ParameterLayout l;
    for (auto& t : table) {
      ParameterID pid { t.id, 1 };
      if (t.kind == 0) l.add(std::make_unique<AudioParameterFloat>(pid, t.name, NormalisableRange<float>(t.mn, t.mx, 0.f, t.skew), t.def));
      else if (t.kind == 1) l.add(std::make_unique<AudioParameterBool>(pid, t.name, t.def > 0.5f));
      else l.add(std::make_unique<AudioParameterChoice>(pid, t.name, StringArray::fromTokens(t.choices, "|", ""), (int) t.def)); }
    return l; }

  const String getName() const override { return "BoxFX"; }
  bool acceptsMidi() const override { return false; }
  bool producesMidi() const override { return false; }
  double getTailLengthSeconds() const override { return 6.0; }
  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override {}
  const String getProgramName(int) override { return {}; }
  void changeProgramName(int, const String&) override {}
  bool hasEditor() const override { return true; }
  AudioProcessorEditor* createEditor() override;
  bool isBusesLayoutSupported(const BusesLayout& l) const override {
    return l.getMainInputChannelSet() == AudioChannelSet::stereo() && l.getMainOutputChannelSet() == AudioChannelSet::stereo(); }
  void getStateInformation(MemoryBlock& d) override { if (auto x = apvts.copyState().createXml()) copyXmlToBinary(*x, d); }
  void setStateInformation(const void* d, int s) override {
    if (auto x = getXmlFromBinary(d, s)) if (x->hasTagName(apvts.state.getType())) apvts.replaceState(ValueTree::fromXml(*x)); }

  void prepareToPlay(double sampleRate, int) override {
    fs = sampleRate; int s = (int) sampleRate;
    for (int c = 0; c < 2; ++c) {
      wRing[c].init(s / 5); revRing[c].init(5 * s); tapeRing[c].init(9 * s); dRing[c].init(4 * s);
      teleHP[c] = {}; teleLP[c] = {}; waterLP[c] = {}; dLP[c] = {}; for (auto& e : eq) e[c] = {};
      teleHP[c].set(1, fs, 500, 0.7, 0); teleLP[c].set(0, fs, 3200, 0.7, 0); held[c] = 0; crCnt[c] = 0; }
    for (int i = 0; i < N; ++i) { sm[i].reset(fs, 0.03); sm[i].setCurrentAndTargetValue(raw[i]->load()); }
    reverb.setSampleRate(fs); reverb.reset();
    speed = 1; lag = 0; wetW = 0; revT = 0; dT = 0.3f * (float) fs; cnt = 0; }
  void releaseResources() override {}

  void processBlock(AudioBuffer<float>& buf, MidiBuffer&) override {
    ScopedNoDenormals nd;
    const int n = buf.getNumSamples(); const float sr = (float) fs, tp = MathConstants<float>::twoPi;
    for (int i = 0; i < N; ++i) sm[i].setTargetValue(raw[i]->load());
    const bool tapeOn = raw[Tape]->load() > 0.5f, sync = raw[DlySync]->load() > 0.5f, ping = raw[DlyPing]->load() > 0.5f;
    const int div = (int) raw[DlyDiv]->load();
    double bpm = 120;
    if (auto* ph = getPlayHead()) if (auto pos = ph->getPosition()) if (auto b = pos->getBpm()) if (*b > 20) bpm = *b;
    static const double beats[6] = { 0.25, 0.5, 0.75, 1.0, 1.5, 2.0 };
    float* ch[2] = { buf.getWritePointer(0), buf.getWritePointer(1) };
    float v[N];

    for (int s = 0; s < n; ++s) {
      for (int i = 0; i < N; ++i) v[i] = sm[i].getNextValue();
      float rs = std::sin(tp * robotPh); robotPh += v[RobotHz] / sr; if (robotPh >= 1) robotPh -= 1;
      float wl[2] = { std::sin(tp * waterPh), std::sin(tp * (waterPh + 0.25f)) }; waterPh += v[WaterRate] / sr; if (waterPh >= 1) waterPh -= 1;
      float tl = std::sin(tp * tremPh); tremPh += v[TremRate] / sr; if (tremPh >= 1) tremPh -= 1;
      float ts = (1 - v[TremShape]) * tl + v[TremShape] * std::tanh(tl * 6.f);
      if ((cnt++ & 15) == 0)
        for (int c = 0; c < 2; ++c) {
          eq[0][c].set(3, fs, 120, 0.7, v[EqLow]); eq[1][c].set(2, fs, v[EqMidF], 0.9, v[EqMid]); eq[2][c].set(4, fs, 7000, 0.7, v[EqHigh]);
          waterLP[c].set(0, fs, (3500 - 2800 * v[Water]) * (1 + 0.35f * wl[c] * v[Water]), 1.2, 0);
          dLP[c].set(0, fs, v[DlyTone], 0.7, 0); }

      float y[2];
      for (int c = 0; c < 2; ++c) {
        float x = ch[c][s];
        if (v[Drive] > 0.001f) { float k = 1 + v[Drive] * 15; x = std::tanh(k * x) / std::sqrt(k); }
        if (v[Tele] > 0.001f) { float b = teleLP[c].process(teleHP[c].process(x)); b = std::tanh(b * 3.f) * 0.6f; x += v[Tele] * (b - x); }
        if (v[Robot] > 0.001f) x += v[Robot] * (x * rs - x);
        if (v[Crush] > 0.001f) {
          if (crCnt[c]-- <= 0) { crCnt[c] = (int) (v[Crush] * v[Crush] * 40); float lv = std::exp2(15.f - 11.f * v[Crush]); held[c] = std::round(x * lv) / lv; }
          x = held[c]; }
        wRing[c].push(x);
        if (v[Water] > 0.001f) { float w = waterLP[c].process(wRing[c].read((6.f + 4.f * v[Water] * wl[c]) * 0.001f * sr)); x += v[Water] * (w - x); }
        x *= 1.f - v[Trem] * 0.5f * (1.f - ts);
        y[c] = eq[2][c].process(eq[1][c].process(eq[0][c].process(x))); }

      // reverse (two overlapping windowed readers)
      int RN = jmax(256, (int) (v[RevTime] * 0.001f * sr));
      for (int c = 0; c < 2; ++c) revRing[c].push(y[c]);
      if (v[Rev] > 0.001f) {
        int tA = revT, tB = (revT + RN / 2) % RN;
        float wA = 0.5f - 0.5f * std::cos(tp * (float) tA / (float) RN), wB = 0.5f - 0.5f * std::cos(tp * (float) tB / (float) RN);
        for (int c = 0; c < 2; ++c) { float r = wA * revRing[c].read(2.0 * tA + 1) + wB * revRing[c].read(2.0 * tB + 1); y[c] += v[Rev] * (r - y[c]); } }
      if (++revT >= RN) revT = 0;

      // tape stop
      double Tn = jmax(1.0, (double) v[TapeTime] * 0.001 * fs);
      speed = tapeOn ? jmax(0.0, speed - 1.0 / Tn) : jmin(1.0, speed + 1.0 / Tn);
      bool act = tapeOn || speed < 1.0;
      if (act) lag = jmin(lag + (1.0 - speed), 8.0 * fs);
      float tg = act ? 1.f : 0.f; wetW += (tg - wetW) * (tg > wetW ? 0.01f : 0.002f);
      if (!act && wetW < 0.001f) { wetW = 0; lag = 0; }
      float gt = (float) jmin(1.0, speed * 8.0);
      for (int c = 0; c < 2; ++c) { tapeRing[c].push(y[c]); if (wetW > 0) y[c] = y[c] * (1 - wetW) + tapeRing[c].read(lag + 1) * gt * wetW; }

      // delay (ping-pong or stereo)
      float tgt = (sync ? (float) (60000.0 / bpm * beats[jlimit(0, 5, div)]) : v[DlyTime]) * 0.001f * sr;
      dT += (jlimit(10.f, 3.9f * sr, tgt) - dT) * 0.0008f;
      float oL = dRing[0].read(dT), oR = dRing[1].read(dT);
      float fl = dLP[0].process(oL) * v[DlyFb], fr = dLP[1].process(oR) * v[DlyFb];
      if (ping) { float m = 0.5f * (y[0] + y[1]); dRing[0].push(m + fr); dRing[1].push(fl); }
      else { dRing[0].push(y[0] + fl); dRing[1].push(y[1] + fr); }
      ch[0][s] = y[0] + oL * v[DlyMix]; ch[1][s] = y[1] + oR * v[DlyMix];
    }
    Reverb::Parameters rp; rp.roomSize = sm[RvSize].getCurrentValue(); rp.damping = sm[RvDamp].getCurrentValue();
    rp.wetLevel = sm[RvMix].getCurrentValue() * 0.33f; rp.dryLevel = 0.5f; rp.width = 1.f; rp.freezeMode = 0.f;
    reverb.setParameters(rp); reverb.processStereo(ch[0], ch[1], n);
    buf.applyGain(Decibels::decibelsToGain(sm[Out].getCurrentValue())); }

  APVTS apvts;
private:
  std::atomic<float>* raw[N]; SmoothedValue<float> sm[N];
  double fs = 44100, speed = 1, lag = 0; float wetW = 0, dT = 0, robotPh = 0, waterPh = 0, tremPh = 0, held[2] {}; int crCnt[2] {}, revT = 0, cnt = 0;
  Ring wRing[2], revRing[2], tapeRing[2], dRing[2]; Bq teleHP[2], teleLP[2], waterLP[2], dLP[2], eq[3][2]; Reverb reverb;
  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BoxProc)
};

// ---------- editor ----------
class BoxEditor : public AudioProcessorEditor {
public:
  explicit BoxEditor(BoxProc& p) : AudioProcessorEditor(&p) {
    const Colour orange(0xffff8a1f);
    for (int i = 0; i < N; ++i) {
      auto& t = table[i]; Component* c = nullptr; Label* l = nullptr;
      if (t.kind == 0) {
        auto* s = new Slider(Slider::RotaryHorizontalVerticalDrag, Slider::TextBoxBelow); s->setTextBoxStyle(Slider::TextBoxBelow, false, 66, 16);
        s->setColour(Slider::rotarySliderFillColourId, orange); s->setColour(Slider::thumbColourId, Colours::white);
        s->setNumDecimalPlacesToDisplay(t.mx - t.mn > 50 ? 0 : 2); s->setDoubleClickReturnValue(true, t.def);
        att.push_back(std::make_shared<APVTS::SliderAttachment>(p.apvts, t.id, *s)); c = s; }
      else if (t.kind == 1) {
        auto* b = new TextButton(t.name); b->setClickingTogglesState(true); b->setColour(TextButton::buttonOnColourId, orange);
        att.push_back(std::make_shared<APVTS::ButtonAttachment>(p.apvts, t.id, *b)); c = b; }
      else {
        auto* cb = new ComboBox(); cb->addItemList(StringArray::fromTokens(t.choices, "|", ""), 1);
        att.push_back(std::make_shared<APVTS::ComboBoxAttachment>(p.apvts, t.id, *cb)); c = cb; }
      if (t.kind != 1) { l = new Label({}, t.name); l->setJustificationType(Justification::centred); addAndMakeVisible(l); labels.add(l); }
      lab[i] = l; ctl[i] = c; addAndMakeVisible(c); comps.add(c); }
    setSize(960, flow(false)); resized(); }

  void paint(Graphics& g) override {
    g.fillAll(Colour(0xff1b1d22)); g.setColour(Colour(0xffff8a1f)); g.setFont(Font(FontOptions(22.f, Font::bold)));
    g.drawText("BoxFX  -  voice & mix toolbox", 14, 8, 500, 28, Justification::left);
    for (auto& pn : panels) {
      g.setColour(Colour(0xff262a31)); g.fillRoundedRectangle(pn.second.toFloat(), 8.f);
      g.setColour(Colours::white.withAlpha(0.8f)); g.setFont(Font(FontOptions(13.f, Font::bold)));
      g.drawText(pn.first, pn.second.getX() + 10, pn.second.getY() + 4, 200, 18, Justification::left); } }
  void resized() override { flow(true); }

private:
  int itemW(int i) const { return table[i].kind == 2 ? 96 : 74; }
  int flow(bool apply) {
    const int W = 960, PH = 132; int x = 10, y = 44;
    if (apply) panels.clear();
    StringArray groups; for (auto& t : table) groups.addIfNotAlreadyThere(t.group);
    for (auto& g : groups) {
      Array<int> it; int pw = 12;
      for (int i = 0; i < N; ++i) if (String(table[i].group) == g) { it.add(i); pw += itemW(i); }
      if (x + pw > W - 10 && x > 10) { x = 10; y += PH + 10; }
      if (apply) {
        panels.push_back({ g, Rectangle<int>(x, y, pw, PH) });
        int ix = x + 6, iy = y + 24;
        for (int i : it) { int w = itemW(i), k = table[i].kind;
          if (k == 0) { lab[i]->setBounds(ix, iy, w, 16); ctl[i]->setBounds(ix, iy + 18, w, 90); }
          else if (k == 1) ctl[i]->setBounds(ix + 4, iy + 34, w - 8, 34);
          else { lab[i]->setBounds(ix, iy, w, 16); ctl[i]->setBounds(ix + 3, iy + 40, w - 6, 26); }
          ix += w; } }
      x += pw + 10; }
    return y + PH + 10; }

  OwnedArray<Component> comps; OwnedArray<Label> labels; Component* ctl[N] {}; Label* lab[N] {};
  std::vector<std::shared_ptr<void>> att; std::vector<std::pair<String, Rectangle<int>>> panels;
};

AudioProcessorEditor* BoxProc::createEditor() { return new BoxEditor(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new BoxProc(); }
