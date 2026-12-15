#include <cstdlib>
#include <xmmintrin.h>
#include "PolySynth/sdk/SynthVoiceSDK.h"
#include "SwarmSynthVoice.h"
#include "Fm6SynthVoice.h"
#include "ScanSynthVoice.h"
#include "Pd8SynthVoice.h"
#include "LayrSynthVoice.h"
#include "MonoSynthVoice.h"
#include "StrgSynthVoice.h"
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
// Renders one factory preset the same way render_presets does, with optional param overrides,
// for tuning work. SINGLE=note:hold:tail:velocity renders one note instead. Usage: render_one <swrm|fm6|scan|pd8|layr|mono|strg> "<preset name>" out.wav [id=value ...]
int main(int argc,char**argv){
  _mm_setcsr(_mm_getcsr()|0x8040);
  struct Eng { const char* tag; std::span<const EnginePreset> presets; std::unique_ptr<InstrumentType> (*make)(); };
  Eng engines[] = { {"swrm", swarmPresets(), &createSwarmSynth}, {"fm6", fm6Presets(), &createFm6Synth}, {"scan", scanPresets(), &createScanSynth}, {"pd8", pd8Presets(), &createPd8Synth}, {"layr", layrPresets(), &createLayrSynth}, {"mono", monoPresets(), &createMonoSynth}, {"strg", strgPresets(), &createStrgSynth} };
  for(auto& eng: engines){ if(std::string(eng.tag)!=argv[1]) continue; for(auto& pr: eng.presets){ if(std::string(pr.name)!=argv[2]) continue;
    std::map<int,float> p; for(int i=0;i<pr.count;i++) p[pr.values[i].paramId]=pr.values[i].value;
    for(int a=4;a<argc;a++){ int id; float v; if(sscanf(argv[a],"%d=%f",&id,&v)==2) p[id]=v; }
    Synthish s(8,p,eng.make()); std::vector<float> L,R;
    if(getenv("DUMP")){ for(size_t id=0;id<s.md.params.size();id++) printf("%d=%g %s\n",(int)id,p.count(id)?p[id]:(s.md.params[id].defaultValue ? (float)*s.md.params[id].defaultValue : 0.f),s.md.params[id].displayName.c_str()); return 0; } const int bpb = 44100*60/120/4/128;
    if(const char* one=getenv("SINGLE")){ int nt=60,vel=100; float hold=1.f,tail=1.f; sscanf(one,"%d:%f:%f:%d",&nt,&hold,&tail,&vel);
      s.on(nt,vel); s.render(L,R,(int)(hold*44100/128)); s.off(nt); s.render(L,R,(int)(tail*44100/128)); wav(argv[3],L,R); return 0; }
    int ch[4][4]={{57,60,64,69},{53,57,60,65},{55,59,62,67},{52,55,59,64}};
    for(int c=0;c<2;c++){ for(int x:ch[c]) s.on(x); s.render(L,R,bpb*12); for(int x:ch[c]) s.off(x); s.render(L,R,bpb*4);}
    s.on(48); s.render(L,R,bpb*8); s.off(48); s.render(L,R,bpb*8);
    wav(argv[3],L,R); return 0; } }
  printf("not found\n"); return 1;
}
