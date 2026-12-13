// Host check for the MONO engine: renders every factory preset with a pattern that fits it
// (bass line, lead line, held chord for the arp, drum hits), a short groove that layers
// several presets the way tracks on the Tracker would, and prints the per-voice cost.
#include <xmmintrin.h>
#include "PolySynth/sdk/SynthVoiceSDK.h"
#include "MonoSynthVoice.h"
#include <chrono>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
using namespace polysynth;

constexpr float kTempo = 120.f;
constexpr int kStep = 44100 * 60 / 120 / 4; // one 1/16 step in samples

// One part = one MONO instrument with Polyphony 1 (all notes go to the same voice).
struct Part {
  std::unique_ptr<InstrumentType> t; Patch::Metadata md; std::unique_ptr<InstrumentVoice> v;
  InstrumentVoice::InstrumentVoiceContext ctx{kTempo};
  double ns = 0; long blocks = 0;
  explicit Part(const std::map<int,float>& p) : t(createMonoSynth()) {
    alignas(16) static char dummy[256]; t->createMetadata(*reinterpret_cast<Patch*>(dummy), md);
    v = t->createVoice(0);
    for(size_t id=0; id<md.params.size(); id++){ auto d=md.params[id].defaultValue; if(p.count(id)) d=p.at(id); v->onParamChange(id,d);} }
  void ev(bool on,int note,int vel=100){ MidiEvent e{}; e.type= on? MidiEvent::Type::kNoteOn : MidiEvent::Type::kNoteOff; e.data.note.note=note; e.data.note.velocity=vel; v->onMidiEvent(ctx,e); }
};

struct Note { float start, len; int note, vel; }; // in 1/16 steps

// Render a note list to a buffer of `steps` 1/16 steps (events quantized to 128-sample blocks).
std::vector<float> play(Part& p, const std::vector<Note>& notes, float steps) {
  const int total = static_cast<int>(steps * kStep) / 128 * 128;
  std::vector<float> out(total);
  static float a[128], b[128];
  struct E { int at; bool on; int note, vel; };
  std::vector<E> evs;
  for (auto& n : notes) { evs.push_back({ int(n.start * kStep), true, n.note, n.vel }); evs.push_back({ int((n.start + n.len) * kStep), false, n.note, 0 }); }
  std::stable_sort(evs.begin(), evs.end(), [](const E& x, const E& y){ return x.at < y.at || (x.at == y.at && !x.on && y.on); });
  size_t ei = 0;
  for (int pos = 0; pos < total; pos += 128) {
    while (ei < evs.size() && evs[ei].at < pos + 128) { p.ev(evs[ei].on, evs[ei].note, evs[ei].vel); ei++; }
    AudioBufferStereoRef o{AudioBufferRef(a),AudioBufferRef(b)};
    auto t0 = std::chrono::steady_clock::now();
    p.v->renderVoiceAudio(p.ctx, std::nullopt, o, {});
    p.ns += std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-t0).count(); p.blocks++;
    std::copy(a, a + 128, out.begin() + pos);
  }
  return out;
}

// ---- patterns (original note material) ----
std::vector<Note> bassLine(int base) {
  // two bars of 1/16s around A, with a few tied (legato) notes for glide/slide
  const int seq[32] = { 0,0,12,0, 0,10,0,3,  0,0,12,7, 5,3,0,-2,  0,0,12,0, 0,10,0,3,  -4,-4,8,-4, -2,-2,10,12 };
  const bool tie[32] = { 0,0,0,0, 0,1,0,0,  0,0,0,1, 0,1,0,0,  0,0,0,0, 0,1,0,0,  0,0,0,0, 0,0,1,1 };
  std::vector<Note> v;
  for (int r = 0; r < 2; r++)
    for (int i = 0; i < 32; i++) v.push_back({ float(r * 32 + i), tie[i] ? 1.15f : 0.55f, base + seq[i], (i % 4 == 0) ? 120 : 90 });
  return v;
}
std::vector<Note> leadLine(int base) {
  const Note m[] = { {0,3,0,110},{3,1,3,100},{4,4,7,110},{8,2,10,100},{10,2.2f,12,100},{12,4,7,110},
                     {16,3,5,110},{19,1,3,100},{20,6,0,110},{26,2,-2,100},{28,4,0,110},
                     {32,2,12,110},{34,2,15,110},{36,6,14,110},{42,2,12,100},{44,4,10,110},{48,8,12,110},{58,4,7,100} };
  std::vector<Note> v; for (auto n : m) { n.note += base; v.push_back(n); } return v;
}
std::vector<Note> chordHold(int base) {
  // two held chords (A minor 7, F major 7) for the arpeggiator
  std::vector<Note> v; for (int x : { 0, 3, 7, 10 }) v.push_back({ 0, 31.5f, base + x, 100 });
  for (int x : { -4, 0, 3, 7 }) v.push_back({ 32, 31.5f, base + x, 100 });
  return v;
}
std::vector<Note> hits(const std::vector<int>& steps, int note, int len64 = 64) {
  std::vector<Note> v; for (int s : steps) if (s < len64) v.push_back({ float(s), 0.5f, note, (s % 8 == 0) ? 120 : 95 }); return v;
}
std::vector<Note> heldNotes(int base) { return { {0,14,base,110},{16,14,base+7,110},{32,14,base+3,110},{48,12,base-2,110} }; }

void wav(const std::string& fn, const std::vector<float>& L, float gain = 0.5f) {
  FILE* f = fopen(fn.c_str(), "wb"); int n = L.size(); int ds = n * 4;
  auto w32=[&](int x){fwrite(&x,4,1,f);}; auto w16=[&](short x){fwrite(&x,2,1,f);};
  fwrite("RIFF",1,4,f); w32(36+ds); fwrite("WAVEfmt ",1,8,f); w32(16); w16(1); w16(2); w32(44100); w32(44100*4); w16(4); w16(16); fwrite("data",1,4,f); w32(ds);
  double ss=0; float peak=0; for (int i=0;i<n;i++){ if(!std::isfinite(L[i])){printf("NAN!\n");break;} ss+=L[i]*L[i]; peak=std::max(peak,std::fabs(L[i])); short s=(short)std::lround(std::clamp(L[i]*gain,-1.f,1.f)*32767); w16(s); w16(s);} fclose(f);
  printf("%-46s peak %.2f rms %.3f\n", fn.c_str(), peak, std::sqrt(ss / std::max(1, n)));
}

std::map<int,float> presetMap(const EnginePreset& pr){ std::map<int,float> p; for(int i=0;i<pr.count;i++) p[pr.values[i].paramId]=pr.values[i].value; return p; }
const EnginePreset* find(const char* name){ for (auto& pr : monoPresets()) if (std::string(pr.name) == name) return &pr; return nullptr; }

int main(int argc, char** argv) {
  _mm_setcsr(_mm_getcsr() | 0x8040);
  std::string out = argc > 1 ? argv[1] : ".";
  int idx = 0;
  double worst = 0;
  for (auto& pr : monoPresets()) {
    Part p(presetMap(pr)); std::string n = pr.name; std::vector<Note> notes; float steps = 64;
    if (n.find("Bass") != std::string::npos || n == "Classic Mono" || n == "Acid Squelch" || n == "Wobble Sub") notes = bassLine(45);
    else if (n.find("Arp") != std::string::npos || n == "Up-Down Pluck" || n == "Random Blips") notes = chordHold(57);
    else if (n == "Analog Kick") notes = hits({ 0,8,16,24,32,40,48,56,58 }, 36);
    else if (n == "Noise Snare") notes = hits({ 8,24,40,56,62 }, 50);
    else if (n == "Tick Hat") { for (int s = 0; s < 64; s += 2) notes.push_back({ float(s), 0.3f, 72, s % 4 ? 70 : 115 }); }
    else if (n == "Laser Zap") notes = hits({ 0,6,12,16,24,30,32,40,46,48 }, 72);
    else if (n == "LFO Trigger" || n == "Random Burble" || n == "Wind Sweep") notes = heldNotes(48);
    else if (n == "Brass Stab" || n == "Clav Pulse") { for (int s : { 0,3,6,10,12,16,19,22,26,28,32,35,38,42,44,48,51,54,58,60 }) notes.push_back({ float(s), 1.2f, 57 + ((s / 16) % 2 ? 5 : 0) + (s % 3 == 0 ? 0 : 7), 110 }); }
    else notes = leadLine(69);
    auto L = play(p, notes, steps + 8);
    char fn[256]; snprintf(fn, sizeof fn, "%s/mono_%02d_%s.wav", out.c_str(), ++idx, n.c_str()); for (char* c = fn + out.size(); *c; c++) if (*c == ' ') *c = '_';
    wav(fn, L);
    worst = std::max(worst, p.ns / (p.blocks * 128.0));
  }
  // Groove: five MONO parts the way five Tracker tracks would play them.
  {
    std::vector<float> mix(int(72 * kStep) / 128 * 128, 0.f);
    auto add = [&](const char* preset, const std::vector<Note>& notes, float g) {
      Part p(presetMap(*find(preset))); auto b = play(p, notes, 72); for (size_t i = 0; i < mix.size() && i < b.size(); i++) mix[i] += g * b[i]; };
    add("Analog Kick", hits({ 0,8,16,24,32,40,48,56 }, 36), 0.9f);
    add("Noise Snare", hits({ 8,24,40,56 }, 50), 0.5f);
    { std::vector<Note> h; for (int s = 0; s < 64; s += 2) h.push_back({ float(s), 0.3f, 72, s % 4 ? 70 : 115 }); add("Tick Hat", h, 0.35f); }
    add("Acid Squelch", bassLine(45), 0.6f);
    add("Arp Bubbles", chordHold(69), 0.3f);
    wav(out + "/mono_groove.wav", mix);
  }
  // Cost of one voice in the heaviest settings (all mixer sources, drive, PWM, arp).
  {
    Part p({ { 9, 1.f }, { 12, 1.f }, { 13, 1.f }, { 4, 0.5f }, { 31, 1.f } }); play(p, chordHold(60), 64);
    printf("MONO: 1 voice, all sources + drive + PWM + arp: %.1f ns/sample; worst preset %.1f ns/sample\n", p.ns / (p.blocks * 128.0), worst);
  }
}
