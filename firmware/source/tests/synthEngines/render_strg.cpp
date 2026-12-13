#include <xmmintrin.h>
#include "PolySynth/sdk/SynthVoiceSDK.h"
#include "StrgSynthVoice.h"
#include <chrono>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
using namespace polysynth;
struct Synthish {
  std::unique_ptr<InstrumentType> t; Patch::Metadata md;
  std::vector<std::unique_ptr<InstrumentVoice>> v; std::vector<int> voiceNote;
  InstrumentVoice::InstrumentVoiceContext ctx{120.f};
  Synthish(int n, const std::map<int,float>& p) : t(createStrgSynth()) {
    alignas(16) static char dummy[256]; t->createMetadata(*reinterpret_cast<Patch*>(dummy), md);
    for(int i=0;i<n;i++){ v.push_back(t->createVoice(i)); voiceNote.push_back(-1);
      for(size_t id=0; id<md.params.size(); id++){ auto d=md.params[id].defaultValue; if(p.count(id)) d=p.at(id); v[i]->onParamChange(id,d);} } }
  void on(int note,int vel=100){ int k=-1; for(size_t i=0;i<v.size();i++) if(!v[i]->isActive()&&voiceNote[i]<0){k=i;break;} if(k<0) for(size_t i=0;i<v.size();i++) if(voiceNote[i]<0){k=i;break;} if(k<0)k=0; voiceNote[k]=note; MidiEvent e{}; e.type=MidiEvent::Type::kNoteOn; e.data.note.note=note; e.data.note.velocity=vel; v[k]->onMidiEvent(ctx,e);}
  void off(int note){ for(size_t i=0;i<v.size();i++) if(voiceNote[i]==note){ MidiEvent e{}; e.type=MidiEvent::Type::kNoteOff; e.data.note.note=note; v[i]->onMidiEvent(ctx,e); voiceNote[i]=-1;} }
  double ns=0, post=0; long blocks=0;
  void render(std::vector<float>& L,std::vector<float>& R,int nb){ static float a[128],b[128];
    for(int bI=0;bI<nb;bI++){ float sl[128]={},sr[128]={}; for(auto& vo: v){ AudioBufferStereoRef o{AudioBufferRef(a),AudioBufferRef(b)}; auto t0=std::chrono::steady_clock::now(); vo->renderVoiceAudio(ctx,std::nullopt,o,{}); ns+=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-t0).count(); for(int i=0;i<128;i++){sl[i]+=a[i];sr[i]+=b[i];} }
      { AudioBufferStereoRef mix{AudioBufferRef(sl),AudioBufferRef(sr)}; auto t0=std::chrono::steady_clock::now(); v[0]->renderPostProcessAudio(ctx,mix); post+=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-t0).count(); }
      blocks++; for(int i=0;i<128;i++){L.push_back(sl[i]);R.push_back(sr[i]);} } }
};
void wav(const char* fn,const std::vector<float>&L,const std::vector<float>&R){ FILE*f=fopen(fn,"wb"); int n=L.size(); int ds=n*4;
  auto w32=[&](int x){fwrite(&x,4,1,f);}; auto w16=[&](short x){fwrite(&x,2,1,f);};
  fwrite("RIFF",1,4,f); w32(36+ds); fwrite("WAVEfmt ",1,8,f); w32(16); w16(1); w16(2); w32(44100); w32(44100*4); w16(4); w16(16); fwrite("data",1,4,f); w32(ds);
  double ss=0; float peak=0; for(int i=0;i<n;i++){ ss+=L[i]*L[i]; if(!std::isfinite(L[i])){printf("NAN!\n");break;} peak=std::max(peak,std::max(std::fabs(L[i]),std::fabs(R[i]))); short l=(short)std::lround(std::clamp(L[i]*0.5f,-1.f,1.f)*32767), r=(short)std::lround(std::clamp(R[i]*0.5f,-1.f,1.f)*32767); w16(l); w16(r);} fclose(f); printf("%-40s peak %.2f rms %.3f\n",fn,peak,std::sqrt(ss/n)); }
int main(int argc,char**argv){
  _mm_setcsr(_mm_getcsr()|0x8040);
  std::string out = argc>1? argv[1] : ".";
  const int bpb = 44100*60/110/4/128;
  int idx=0;
  for(auto& pr: strgPresets()){
    std::map<int,float> p; for(int i=0;i<pr.count;i++) p[pr.values[i].paramId]=pr.values[i].value;
    Synthish s(8,p); std::vector<float> L,R; std::string n=pr.name;
    if(n=="String Bass"){ int seq[16]={45,45,57,45, 43,43,55,43, 41,41,53,41, 40,40,52,47};
      for(int k=0;k<32;k++){ int nt=seq[k%16]+12; s.on(nt); s.render(L,R,bpb*1.4); s.off(nt); s.render(L,R,bpb*2-(int)(bpb*1.4)); } s.render(L,R,bpb*8);}
    else if(n=="Pizz Ensemble"){ int arp[16]={57,64,69,72, 53,60,65,69, 55,62,67,71, 52,59,64,67};
      for(int r=0;r<2;r++) for(int k=0;k<16;k++){ s.on(arp[k],80+20*(k%2==0)); s.render(L,R,bpb*1); s.off(arp[k]); s.render(L,R,bpb*1);} s.render(L,R,bpb*10);}
    else { int ch[4][4]={{57,60,64,69},{53,57,60,65},{55,59,62,67},{52,55,59,64}}; int len=16;
      for(int c=0;c<4;c++){ for(int x:ch[c]) s.on(x); s.render(L,R,bpb*len-bpb); for(int x:ch[c]) s.off(x); s.render(L,R,bpb);} s.render(L,R,bpb*20);}
    char fn[256]; snprintf(fn,sizeof fn,"%s/%02d_%s.wav",out.c_str(),++idx,n.c_str()); for(char* c=fn;*c;c++) if(*c==' ') *c='_';
    wav(fn,L,R);
  }
  for(auto cfg: std::vector<std::map<int,float>>{ {}, {{2,1.f},{3,1.f},{5,0.5f}} }){
    Synthish s(1,cfg); std::vector<float>L,R; s.on(60); s.render(L,R,4000);
    printf("1 voice (%s): %.1f ns/sample, ensemble %.1f ns/sample\n", cfg.empty()?"2 registers":"all registers + bow", s.ns/(s.blocks*128.0), s.post/(s.blocks*128.0)); }
  { Synthish s(1,{{27,2.f},{22,3.f}}); std::vector<float>L,R; s.on(60); s.render(L,R,4000); printf("deep ensemble + 8-stage phaser (per instrument): %.1f ns/sample\n", s.post/(s.blocks*128.0)); }
}
