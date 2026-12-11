#include <xmmintrin.h>
#include "PolySynth/sdk/SynthVoiceSDK.h"
#include "SwarmSynthVoice.h"
#include "Fm6SynthVoice.h"
#include "ScanSynthVoice.h"
#include "Pd8SynthVoice.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>
using namespace polysynth;
struct Synthish {
  std::unique_ptr<InstrumentType> t;
  Patch::Metadata md;
  std::vector<std::unique_ptr<InstrumentVoice>> v;
  std::vector<int> voiceNote;
  InstrumentVoice::InstrumentVoiceContext ctx{120.f};
  Synthish(int n, const std::map<int,float>& p, std::unique_ptr<InstrumentType> type = createSwarmSynth()) : t(std::move(type)) {
    alignas(16) static char dummy[256]; t->createMetadata(*reinterpret_cast<Patch*>(dummy), md);
    for(int i=0;i<n;i++){ v.push_back(t->createVoice(i)); voiceNote.push_back(-1);
      for(size_t id=0; id<md.params.size(); id++){ auto d=md.params[id].defaultValue; if(p.count(id)) d=p.at(id); if(d) v[i]->onParamChange(id,d);} }
  }
  void on(int note,int vel=100){ int k=0; for(size_t i=0;i<v.size();i++) if(!v[i]->isActive()){k=i;break;} voiceNote[k]=note; MidiEvent e{}; e.type=MidiEvent::Type::kNoteOn; e.data.note.note=note; e.data.note.velocity=vel; v[k]->onMidiEvent(ctx,e);}  
  void off(int note){ for(size_t i=0;i<v.size();i++) if(voiceNote[i]==note){ MidiEvent e{}; e.type=MidiEvent::Type::kNoteOff; e.data.note.note=note; v[i]->onMidiEvent(ctx,e); voiceNote[i]=-1;} }
  double ns=0, post=0; long blocks=0;
  void render(std::vector<float>& L,std::vector<float>& R,int nblocks){ static float a[128],b[128];
    for(int bI=0;bI<nblocks;bI++){ float sl[128]={},sr[128]={}; for(auto& vo: v){ AudioBufferStereoRef o{AudioBufferRef(a),AudioBufferRef(b)}; auto t0=std::chrono::steady_clock::now(); vo->renderVoiceAudio(ctx,std::nullopt,o,{}); if(md.outputChannels==Patch::Metadata::OutputChannels::kMono) std::copy(a,a+128,b); /* the firmware plays mono engines on both sides */ ns+=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-t0).count(); for(int i=0;i<128;i++){sl[i]+=a[i];sr[i]+=b[i];} }
      { AudioBufferStereoRef mix{AudioBufferRef(sl),AudioBufferRef(sr)}; auto t0=std::chrono::steady_clock::now(); v[0]->renderPostProcessAudio(ctx,mix); post+=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-t0).count(); }
      blocks++; for(int i=0;i<128;i++){L.push_back(sl[i]);R.push_back(sr[i]);} } }
};
void wav(const char* fn,const std::vector<float>&L,const std::vector<float>&R){ FILE*f=fopen(fn,"wb"); int n=L.size(); int ds=n*4; 
  auto w32=[&](int x){fwrite(&x,4,1,f);}; auto w16=[&](short x){fwrite(&x,2,1,f);};
  fwrite("RIFF",1,4,f); w32(36+ds); fwrite("WAVEfmt ",1,8,f); w32(16); w16(1); w16(2); w32(44100); w32(44100*4); w16(4); w16(16); fwrite("data",1,4,f); w32(ds);
  double ss=0; float peak=0; for(int i=0;i<n;i++){ ss+=L[i]*L[i]; if(!std::isfinite(L[i])){printf("NAN!\n");break;} peak=std::max(peak,std::max(std::fabs(L[i]),std::fabs(R[i]))); short l=(short)std::lround(std::clamp(L[i]*0.5f,-1.f,1.f)*32767), r=(short)std::lround(std::clamp(R[i]*0.5f,-1.f,1.f)*32767); w16(l); w16(r);} fclose(f); printf("%s peak %.2f rms %.3f\n",fn,peak,std::sqrt(ss/n)); }

#include <string>
int main(int argc,char**argv){
  _mm_setcsr(_mm_getcsr()|0x8040);
  std::string out = argc>1? argv[1] : ".";
  struct Eng { const char* tag; std::span<const EnginePreset> presets; std::unique_ptr<InstrumentType> (*make)(); };
  Eng engines[] = { {"swrm", swarmPresets(), &createSwarmSynth}, {"fm6", fm6Presets(), &createFm6Synth}, {"scan", scanPresets(), &createScanSynth}, {"pd8", pd8Presets(), &createPd8Synth} };
  for(auto& eng: engines) for(auto& pr: eng.presets){
    std::map<int,float> p; for(int i=0;i<pr.count;i++) p[pr.values[i].paramId]=pr.values[i].value;
    Synthish s(8,p,eng.make()); std::vector<float> L,R;
    const int bpb = 44100*60/120/4/128; // blocks per 16th at 120 bpm
    std::string n=pr.name;
    bool bass = n=="Fat Bass"||n=="Acid Feedback"||n=="Solid Bass"||n=="Wave Bass"||n=="Reso Bass"; bool lead = n=="Swarm Lead"||n=="Sync Lead"||n=="Mega Unison"||n=="Cross Growl"||n=="Harmonic Lead"||n=="Wood Flute"||n=="Pulse Lead"||n=="Reso Sweep Lead"||n=="Breath Flute"||n=="Reso Lead";
    if(bass){ int seq[16]={36,36,48,36, 39,36,43,36, 36,48,36,46, 41,36,39,43};
      for(int k=0;k<32;k++){ int nt=seq[k%16]; s.on(nt); s.render(L,R,bpb*0.6); s.off(nt); s.render(L,R,bpb-(int)(bpb*0.6)); } s.render(L,R,bpb*8);}
    else if(lead){ int seq[]={69,72,76,74,72,71,72,67}; for(int k=0;k<8;k++){ s.on(seq[k]); s.render(L,R,bpb*3); if(k<7){ s.on(seq[k+1]); s.off(seq[k]); s.off(seq[k+1]); } else s.off(seq[k]); s.render(L,R,bpb*1);} s.render(L,R,bpb*12);}
    else { int ch[4][4]={{57,60,64,69},{53,57,60,65},{55,59,62,67},{52,55,59,64}}; int len = (n=="Pluck Stack"||n=="Gate Chords"||n=="Glass Bell"||n=="Marimba"||n=="Clavi Pluck"||n=="Tine Piano"||n=="Glass Keys"||n=="Bell Tines"||n=="8-bit Pluck"||n=="Metal Keys"||n=="Stepped Sweep"||n=="Digital Piano"||n=="Saw Pulse Keys"||n=="Ring Bell"||n=="Pulse Clav")?8:16;
      for(int c=0;c<4;c++){ for(int x:ch[c]) s.on(x); s.render(L,R,bpb*len-bpb); for(int x:ch[c]) s.off(x); s.render(L,R,bpb);} s.render(L,R,bpb*24);}  
    std::string fn=out+"/"+eng.tag+"_"+n+".wav"; for(auto&c:fn) if(c==' ') c='_';
    wav(fn.c_str(),L,R);
  }
  // CPU: 1 sounding voice per wave/unison
  for(int w=0;w<6;w++) for(int u: {0,3}){ Synthish s(1,{{0,(float)w},{42,(float)u}}); std::vector<float>L,R; s.on(60); s.render(L,R,4000); printf("wave %d unison %d: %.1f ns/sample\n",w,u+1,s.ns/(s.blocks*128.0)); }
  for(int alg: {0,4,31}){ std::map<int,float> p{{0,(float)alg}}; for(int o=0;o<6;o++) p[5+o*10+3]=90; Synthish s(1,p,createFm6Synth()); std::vector<float>L,R; s.on(60); s.render(L,R,4000); printf("fm6 algorithm %d, 6 ops on: %.1f ns/sample\n",alg+1,s.ns/(s.blocks*128.0)); }
  { Synthish s(1,{{77,2}},createFm6Synth()); std::vector<float>L,R; s.on(60); s.render(L,R,4000); printf("fm6 chorus (per instrument): %.1f ns/sample\n", s.post/(s.blocks*128.0)); }
  for(int u: {0,3}){ Synthish s(1,{{22,0.7f},{50,(float)u}},createScanSynth()); std::vector<float>L,R; s.on(60); s.render(L,R,4000); printf("scan 2 osc, unison %d: %.1f ns/sample\n",u+1,s.ns/(s.blocks*128.0)); }
  for(int m: {0,2}){ Synthish s(1,{{0,(float)m}},createPd8Synth()); std::vector<float>L,R; s.on(60); s.render(L,R,4000); printf("pd8 line mode %d: %.1f ns/sample\n",m,s.ns/(s.blocks*128.0)); }
  { Synthish s(8,{}); std::vector<float>L,R; s.render(L,R,4000); printf("8 idle voices: %.2f ns/sample\n", s.ns/(s.blocks*128.0)); }
}
