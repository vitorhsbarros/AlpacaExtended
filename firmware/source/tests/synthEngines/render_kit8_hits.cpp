// Renders single KIT8 hits to mono WAV files for A/B checks against reference recordings.
// Usage: [KIT=909|606] kit8_hits <out.wav> <note> <seconds> [paramId=value ...]
#include <xmmintrin.h>
#include "PolySynth/sdk/SynthVoiceSDK.h"
#include "Kit8SynthVoice.h"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
using namespace polysynth;
int main(int argc, char** argv) {
  _mm_setcsr(_mm_getcsr() | 0x8040);
  const char* kit = std::getenv("KIT"); std::string k = kit ? kit : "808";
  auto t = k == "909" ? createKit9Synth() : k == "606" ? createKit6Synth() : createKit8Synth(); Patch::Metadata md; alignas(16) static char dummy[256];
  t->createMetadata(*reinterpret_cast<Patch*>(dummy), md);
  auto v = t->createVoice(0);
  std::vector<float> p(md.params.size()); for (size_t i = 0; i < p.size(); i++) p[i] = *md.params[i].defaultValue;
  p[md.params.size() - 2] = 0.f; // Width 0 (mono, centre)
  for (int i = 4; i < argc; i++) { std::string a = argv[i]; auto e = a.find('='); p[std::stoi(a.substr(0, e))] = std::stof(a.substr(e + 1)); }
  for (size_t i = 0; i < p.size(); i++) v->onParamChange(i, p[i]);
  InstrumentVoice::InstrumentVoiceContext ctx{120.f};
  MidiEvent e{}; e.type = MidiEvent::Type::kNoteOn; e.data.note.note = std::atoi(argv[2]); e.data.note.velocity = 127; v->onMidiEvent(ctx, e);
  const int n = int(std::atof(argv[3]) * 44100) / 128 * 128; std::vector<float> out(n); static float a[128], b[128];
  for (int pos = 0; pos < n; pos += 128) { AudioBufferStereoRef o{AudioBufferRef(a),AudioBufferRef(b)}; v->renderVoiceAudio(ctx, std::nullopt, o, {}); for (int i = 0; i < 128; i++) out[pos + i] = 0.5f * (a[i] + b[i]); }
  FILE* f = fopen(argv[1], "wb"); int ds = n * 2; auto w32=[&](int x){fwrite(&x,4,1,f);}; auto w16=[&](short x){fwrite(&x,2,1,f);};
  fwrite("RIFF",1,4,f); w32(36+ds); fwrite("WAVEfmt ",1,8,f); w32(16); w16(1); w16(1); w32(44100); w32(44100*2); w16(2); w16(16); fwrite("data",1,4,f); w32(ds);
  float pk = 0; for (float x : out) pk = std::max(pk, std::fabs(x));
  for (float x : out) w16((short)std::lround(std::clamp(x * 0.7f / std::max(pk, 1e-6f), -1.f, 1.f) * 32767)); fclose(f);
  printf("%s peak %.3f\n", argv[1], pk);
}
