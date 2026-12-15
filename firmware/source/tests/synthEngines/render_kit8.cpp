// Host check for the 808/909/606 drum engine (KIT=909 or KIT=606 picks the model): a tour of every drum, a few grooves on a selection of
// presets, every preset on a short beat, and the cost per sounding voice.
// One KIT8 instrument with a pool of voices; each hit takes a free voice (else the oldest),
// the way the Tracker gives a part's notes to its voices.
#include <xmmintrin.h>
#include "PolySynth/sdk/SynthVoiceSDK.h"
#include "Kit8SynthVoice.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <span>
#include <string>
#include <vector>
using namespace polysynth;

constexpr int kVoices = 8;

std::string gKit = "808";
std::unique_ptr<InstrumentType> make() { return gKit == "909" ? createKit9Synth() : gKit == "606" ? createKit6Synth() : createKit8Synth(); }
std::span<const EnginePreset> presets() { return gKit == "909" ? kit9Presets() : gKit == "606" ? kit6Presets() : kit8Presets(); }
struct Kit {
  std::unique_ptr<InstrumentType> t; Patch::Metadata md; std::vector<std::unique_ptr<InstrumentVoice>> v;
  std::vector<long> age; long clock = 0; float bpm = 120.f;
  InstrumentVoice::InstrumentVoiceContext ctx{120.f};
  double ns = 0; long voiceBlocks = 0;
  explicit Kit(const std::map<int,float>& p) : t(make()) {
    alignas(16) static char dummy[256]; t->createMetadata(*reinterpret_cast<Patch*>(dummy), md);
    for (int i = 0; i < kVoices; i++) { v.push_back(t->createVoice(i)); age.push_back(0);
      for(size_t id=0; id<md.params.size(); id++){ auto d=md.params[id].defaultValue; if(p.count(id)) d=p.at(id); v[i]->onParamChange(id,d);} } }
  void hit(int note, int vel) {
    int best = 0;
    for (int i = 0; i < kVoices; i++) { if (!v[i]->isActive()) { best = i; break; } if (age[i] < age[best]) best = i; }
    MidiEvent e{}; e.type = MidiEvent::Type::kNoteOn; e.data.note.note = note; e.data.note.velocity = vel; v[best]->onMidiEvent(ctx, e);
    e.type = MidiEvent::Type::kNoteOff; v[best]->onMidiEvent(ctx, e); // tracker sends a note-off soon after; must not cut
    age[best] = ++clock;
  }
};

struct Hit { float step; int note, vel; };

std::vector<float> L_, R_;
void render(Kit& k, const std::vector<Hit>& hits, float steps, float bpm, std::vector<float>& L, std::vector<float>& R, float g = 1.f) {
  const float stepLen = 44100.f * 60.f / bpm / 4.f;
  const int total = static_cast<int>(steps * stepLen) / 128 * 128;
  const size_t base = L.size();
  L.resize(base + total, 0.f); R.resize(base + total, 0.f);
  static float a[128], b[128];
  size_t hi = 0;
  std::vector<Hit> hs = hits; std::stable_sort(hs.begin(), hs.end(), [](auto& x, auto& y){ return x.step < y.step; });
  for (int pos = 0; pos < total; pos += 128) {
    while (hi < hs.size() && hs[hi].step * stepLen < pos + 128) { k.hit(hs[hi].note, hs[hi].vel); hi++; }
    for (auto& v : k.v) {
      if (!v->isActive()) continue;
      AudioBufferStereoRef o{AudioBufferRef(a),AudioBufferRef(b)};
      auto t0 = std::chrono::steady_clock::now();
      v->renderVoiceAudio(k.ctx, std::nullopt, o, {});
      k.ns += std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-t0).count(); k.voiceBlocks++;
      for (int i = 0; i < 128; i++) { L[base + pos + i] += g * a[i]; R[base + pos + i] += g * b[i]; }
    }
  }
}

void wav(const std::string& fn, const std::vector<float>& L, const std::vector<float>& R, float gain = 0.5f) {
  FILE* f = fopen(fn.c_str(), "wb"); int n = L.size(); int ds = n * 4;
  auto w32=[&](int x){fwrite(&x,4,1,f);}; auto w16=[&](short x){fwrite(&x,2,1,f);};
  fwrite("RIFF",1,4,f); w32(36+ds); fwrite("WAVEfmt ",1,8,f); w32(16); w16(1); w16(2); w32(44100); w32(44100*4); w16(4); w16(16); fwrite("data",1,4,f); w32(ds);
  float peak=0; for (int i=0;i<n;i++){ if(!std::isfinite(L[i])||!std::isfinite(R[i])){printf("NAN!\n");break;} peak=std::max({peak,std::fabs(L[i]),std::fabs(R[i])});
    w16((short)std::lround(std::clamp(L[i]*gain,-1.f,1.f)*32767)); w16((short)std::lround(std::clamp(R[i]*gain,-1.f,1.f)*32767)); } fclose(f);
  printf("%-44s peak %.2f  %.1f s\n", fn.c_str(), peak, n / 44100.f);
}

std::map<int,float> presetMap(const EnginePreset& pr){ std::map<int,float> p; for(int i=0;i<pr.count;i++) p[pr.values[i].paramId]=pr.values[i].value; return p; }
const EnginePreset* find(const char* name){ for (auto& pr : presets()) if (std::string(pr.name) == name) return &pr; return nullptr; }

enum { BD = 36, RS, SD, CP, CB, LT, CH, MT, MA, HT, OH, CY };

// Patterns: x = normal hit, X = accent; one char per 1/16 step. Original patterns.
void lane(std::vector<Hit>& v, const char* p, int note, int bars = 1, int off = 0) {
  int n = strlen(p);
  for (int b = 0; b < bars; b++) for (int i = 0; i < n; i++) {
    if (p[i] == 'x') v.push_back({ float(off + b * n + i), note, 92 });
    if (p[i] == 'X') v.push_back({ float(off + b * n + i), note, 127 });
  }
}

std::vector<Hit> electro(int bars) { std::vector<Hit> v;
  lane(v, "X.....x...X.....X.....x.......x.", BD, bars / 2);
  lane(v, "....X.......X.......X.......X..x", SD, bars / 2);
  lane(v, "x.x.x.x.x.x.xxx.x.x.x.x.x.x.x.X.", CH, bars / 2);
  lane(v, "......................x.....x...", CB, bars / 2);
  return v; }
std::vector<Hit> boombap(int bars) { std::vector<Hit> v;
  lane(v, "X......x..X.....X.x.......x.....", BD, bars / 2);
  lane(v, "....X.......X.......X.......X...", SD, bars / 2);
  lane(v, "x.x.x.x.x.x.x.X.x.x.x.x.x.x.x.x.", CH, bars / 2);
  lane(v, "..............x...............x.", OH, bars / 2);
  lane(v, "...............x.......x........", RS, bars / 2);
  return v; }
std::vector<Hit> house(int bars) { std::vector<Hit> v;
  lane(v, "X...X...X...X...", BD, bars);
  lane(v, "....X.......X...", CP, bars);
  lane(v, "..X...X...X...X.", OH, bars);
  lane(v, "x.xx.x.xx.x.x.xx", CH, bars);
  lane(v, "...x......x....x", MA, bars);
  return v; }
std::vector<Hit> trap(int bars) { std::vector<Hit> v;
  lane(v, "X.........X..x..X.......x.X.....", BD, bars / 2);
  lane(v, "........X...............X.......", CP, bars / 2);
  lane(v, "x.x.x.x.xxxxx.x.x.x.x.x.x.xxxxxx", CH, bars / 2);
  return v; }
std::vector<Hit> latin(int bars) { std::vector<Hit> v;
  lane(v, "X.......X.......", BD, bars);
  lane(v, "..x..x....x..x..", HT, bars);
  lane(v, "x.....x.....x...", LT, bars);
  lane(v, "...x.......x..x.", MT, bars);
  lane(v, "X..x..x...x..x..", RS, bars);
  lane(v, "x.xxx.xxx.xxx.xx", MA, bars);
  lane(v, "X...x...X...x.x.", CB, bars);
  return v; }

std::vector<Hit> techno(int bars) { std::vector<Hit> v;
  lane(v, "X...X...X...X...", BD, bars);
  lane(v, "....x.......x...", CP, bars);
  lane(v, "..X...X...X...X.", OH, bars);
  lane(v, "xx.xxx.xxx.xxx.x", CH, bars);
  lane(v, "x.x.x.x.x.x.x.x.", CB, bars); // ride on the 909
  lane(v, "..........x.....", RS, bars);
  return v; }
std::vector<Hit> acid606(int bars) { std::vector<Hit> v;
  lane(v, "X.....x...X.x...", BD, bars);
  lane(v, "....X.......X..x", SD, bars);
  lane(v, "xxXxxxXxxxXxxxXx", CH, bars);
  lane(v, "..............x.", OH, bars);
  lane(v, ".........x...x..", LT, bars);
  return v; }

int main(int argc, char** argv) {
  _mm_setcsr(_mm_getcsr() | 0x8040);
  std::string out = argc > 1 ? argv[1] : ".";
  if (const char* k = std::getenv("KIT")) gKit = k;
  const std::string pre = out + "/kit" + gKit + "_";
  // 1. Tour: every drum alone on the Classic Kit, then a tom fill and the hat choke.
  {
    Kit k(presetMap(*find((gKit + " Classic").c_str()))); std::vector<float> L, R;
    std::vector<Hit> h; float s = 0;
    std::vector<int> drums = gKit == "606" ? std::vector<int>{ BD, SD, LT, HT, CH, OH, CY }
                           : gKit == "909" ? std::vector<int>{ BD, SD, LT, MT, HT, RS, CP, CH, OH, CY, CB }
                                           : std::vector<int>{ BD, SD, LT, MT, HT, RS, CP, CB, CH, OH, CY, MA };
    for (int n : drums) { h.push_back({ s, n, 110 }); s += n == CY || n == OH || (n == CB && gKit == "909") ? 12 : 6; }
    for (int i = 0; i < 4; i++) h.push_back({ s + i, HT, 100 }); for (int i = 4; i < 8; i++) h.push_back({ s + i, MT, 100 }); for (int i = 8; i < 12; i++) h.push_back({ s + i, LT, 110 });
    h.push_back({ s + 12, BD, 127 }); h.push_back({ s + 12, CY, 120 }); s += 28;
    for (int i = 0; i < 16; i += 4) { h.push_back({ s + i, OH, 110 }); h.push_back({ s + i + 2, CH, 100 }); } s += 20;
    render(k, h, s, 120, L, R); wav(pre + "tour.wav", L, R);
  }
  // 2. Grooves on presets.
  struct G { const char* preset; std::vector<Hit> (*pat)(int); float bpm; };
  const std::vector<G> g808 = { { "808 Classic", electro, 112 }, { "Long Boom", electro, 112 }, { "Dusty Hip Hop", boombap, 92 },
                        { "House Kit", house, 124 }, { "Trap Sub", trap, 140 }, { "Conga Jam", latin, 118 }, { "Distorted", electro, 120 } };
  const std::vector<G> g909 = { { "909 Classic", techno, 128 }, { "Techno Floor", techno, 132 }, { "House Groove", house, 124 },
                        { "Garage Shuffle", boombap, 96 }, { "Acid Night", electro, 124 }, { "Breaks 909", boombap, 100 }, { "Industrial 909", techno, 135 } };
  const std::vector<G> g606 = { { "606 Classic", acid606, 124 }, { "Tiny Electro", electro, 112 }, { "Acid Box", acid606, 128 },
                        { "Synth Pop 606", electro, 118 }, { "Cold Wave", boombap, 104 }, { "Breakbeat 606", boombap, 96 }, { "Crunch 606", acid606, 130 } };
  const auto& grooves = gKit == "909" ? g909 : gKit == "606" ? g606 : g808;
  std::vector<float> DL, DR;
  for (auto& g : grooves) {
    const EnginePreset* pr = find(g.preset); if (!pr) { printf("missing preset %s\n", g.preset); continue; }
    Kit k(presetMap(*pr)); std::vector<float> L, R;
    render(k, g.pat(4), 64, g.bpm, L, R);
    std::string n = g.preset; for (auto& c : n) if (c == ' ') c = '_';
    wav(pre + "groove_" + n + ".wav", L, R);
    DL.insert(DL.end(), L.begin(), L.end()); DR.insert(DR.end(), R.begin(), R.end());
  }
  wav(pre + "demo.wav", DL, DR);
  // 3. Every preset on one bar.
  {
    std::vector<float> L, R; double worst = 0; int idx = 0;
    for (auto& pr : presets()) {
      Kit k(presetMap(pr)); std::vector<float> l, r; auto pat = electro(2);
      lane(pat, "......x.....x...", CY, 1, 16); lane(pat, "....x..x..x.....", LT, 1, 16);
      render(k, pat, 36, 120, l, r);
      L.insert(L.end(), l.begin(), l.end()); R.insert(R.end(), r.begin(), r.end());
      worst = std::max(worst, k.ns / (k.voiceBlocks * 128.0)); ++idx;
    }
    wav(pre + "all_presets.wav", L, R);
    printf("%d presets\n", idx);
  }
  // 4. Cost per sounding voice, per drum.
  for (int n : { BD, SD, LT, RS, CP, CB, CH, OH, CY, MA }) {
    if (gKit == "606" && (n == RS || n == CP || n == CB || n == MA)) continue;
    if (gKit == "909" && n == MA) continue;
    Kit k({}); std::vector<float> L, R; std::vector<Hit> h; for (int i = 0; i < 64; i += 8) h.push_back({ float(i), n, 100 });
    render(k, h, 64, 120, L, R);
    printf("drum %d: %.1f ns/sample per sounding voice\n", n, k.ns / (k.voiceBlocks * 128.0));
  }
}
