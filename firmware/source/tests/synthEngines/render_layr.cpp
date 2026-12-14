// Host check for the LAYR engine: renders every factory preset to WAV, a longer "Crystal Halo"
// demo (dry and through a stand-in hall reverb, like a Reverb send on the Tracker), and prints
// the per-voice render cost on this machine.
#include <xmmintrin.h>
#include "PolySynth/sdk/SynthVoiceSDK.h"
#include "LayrSynthVoice.h"
#include <chrono>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
using namespace polysynth;
struct Synthish {
  std::unique_ptr<InstrumentType> t; Patch::Metadata md;
  std::vector<std::unique_ptr<InstrumentVoice>> v; std::vector<int> voiceNote; int rr=0;
  InstrumentVoice::InstrumentVoiceContext ctx{120.f};
  Synthish(int n, const std::map<int,float>& p) : t(createLayrSynth()) {
    alignas(16) static char dummy[256]; t->createMetadata(*reinterpret_cast<Patch*>(dummy), md);
    for(int i=0;i<n;i++){ v.push_back(t->createVoice(i)); voiceNote.push_back(-1);
      for(size_t id=0; id<md.params.size(); id++){ auto d=md.params[id].defaultValue; if(p.count(id)) d=p.at(id); v[i]->onParamChange(id,d);} } }
  void on(int note,int vel=100){ int k=-1; int n=v.size();
    for(int j=0;j<n;j++){int i=(rr+j)%n; if(!v[i]->isActive()&&voiceNote[i]<0){k=i;break;}}
    if(k<0) for(int j=0;j<n;j++){int i=(rr+j)%n; if(voiceNote[i]<0){k=i;break;}} if(k<0)k=rr%n; rr=k+1;
    voiceNote[k]=note; MidiEvent e{}; e.type=MidiEvent::Type::kNoteOn; e.data.note.note=note; e.data.note.velocity=vel; v[k]->onMidiEvent(ctx,e);}
  void off(int note){ for(size_t i=0;i<v.size();i++) if(voiceNote[i]==note){ MidiEvent e{}; e.type=MidiEvent::Type::kNoteOff; e.data.note.note=note; v[i]->onMidiEvent(ctx,e); voiceNote[i]=-1;} }
  double ns=0, post=0; long blocks=0;
  void render(std::vector<float>& L,std::vector<float>& R,int nb){ static float a[128],b[128];
    for(int bI=0;bI<nb;bI++){ float sl[128]={},sr[128]={}; for(auto& vo: v){ AudioBufferStereoRef o{AudioBufferRef(a),AudioBufferRef(b)}; auto t0=std::chrono::steady_clock::now(); vo->renderVoiceAudio(ctx,std::nullopt,o,{}); ns+=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-t0).count(); for(int i=0;i<128;i++){sl[i]+=a[i];sr[i]+=b[i];} }
      { AudioBufferStereoRef mix{AudioBufferRef(sl),AudioBufferRef(sr)}; auto t0=std::chrono::steady_clock::now(); v[0]->renderPostProcessAudio(ctx,mix); post+=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-t0).count(); }
      blocks++; for(int i=0;i<128;i++){L.push_back(sl[i]);R.push_back(sr[i]);} } }
};

// Stand-in hall reverb for the demo only (8-line feedback delay network). On the Tracker the
// same job is done by the track's Reverb send.
struct Hall {
  static constexpr int N=8; std::vector<float> d[N]; int len[N], pos[N]={}; float lp[N]={}; float g;
  std::vector<float> pre; int pp=0;
  Hall(float rt60){ const int L[N]={1557,1617,1491,1422,1277,1356,1188,1116}; for(int i=0;i<N;i++){len[i]=L[i]*2; d[i].assign(len[i],0.f);} g=0; pre.assign(900,0.f);
    rt=rt60; }
  float rt;
  void run(std::vector<float>& L,std::vector<float>& R,float mix){
    for(size_t n=0;n<L.size();n++){
      float in=0.5f*(L[n]+R[n]); float x=pre[pp]; pre[pp]=in; pp=(pp+1)%pre.size();
      float o[N]; for(int i=0;i<N;i++) o[i]=d[i][pos[i]];
      // Hadamard mix
      float h[N]; for(int i=0;i<N;i++){ float s=0; for(int j=0;j<N;j++) s+= ((__builtin_popcount(i&j)&1)?-1.f:1.f)*o[j]; h[i]=s*0.35355f; }
      float wl=0,wr=0;
      for(int i=0;i<N;i++){ float gi=std::pow(10.f,-3.f*len[i]/(44100.f*rt)); lp[i]+=0.45f*(h[i]-lp[i]); d[i][pos[i]]=lp[i]*gi + x*0.5f; pos[i]=(pos[i]+1)%len[i]; if(i&1) wr+=o[i]; else wl+=o[i]; }
      L[n]=L[n]*(1-mix*0.5f)+wl*mix*0.5f; R[n]=R[n]*(1-mix*0.5f)+wr*mix*0.5f; } }
};

void wav(const char* fn,const std::vector<float>&L,const std::vector<float>&R, float gain=0.5f){ FILE*f=fopen(fn,"wb"); int n=L.size(); int ds=n*4;
  auto w32=[&](int x){fwrite(&x,4,1,f);}; auto w16=[&](short x){fwrite(&x,2,1,f);};
  fwrite("RIFF",1,4,f); w32(36+ds); fwrite("WAVEfmt ",1,8,f); w32(16); w16(1); w16(2); w32(44100); w32(44100*4); w16(4); w16(16); fwrite("data",1,4,f); w32(ds);
  double ss=0; float peak=0; for(int i=0;i<n;i++){ ss+=L[i]*L[i]; if(!std::isfinite(L[i])){printf("NAN!\n");break;} peak=std::max(peak,std::max(std::fabs(L[i]),std::fabs(R[i]))); short l=(short)std::lround(std::clamp(L[i]*gain,-1.f,1.f)*32767), r=(short)std::lround(std::clamp(R[i]*gain,-1.f,1.f)*32767); w16(l); w16(r);} fclose(f); printf("%-44s peak %.2f rms %.3f\n",fn,peak,std::sqrt(ss/n)); }

std::map<int,float> presetMap(const EnginePreset& pr){ std::map<int,float> p; for(int i=0;i<pr.count;i++) p[pr.values[i].paramId]=pr.values[i].value; return p; }

int main(int argc,char**argv){
  _mm_setcsr(_mm_getcsr()|0x8040);
  std::string out = argc>1? argv[1] : ".";
  const int bpb = 44100*60/90/4/128; // 90 BPM, blocks per 16th
  int idx=0;
  for(auto& pr: layrPresets()){
    Synthish s(8,presetMap(pr)); std::vector<float> L,R; std::string n=pr.name;
    if(n=="Spark Bass"||n=="Round Bass"){ int seq[8]={38,38,50,38,41,43,45,36};
      for(int k=0;k<16;k++){ int nt=seq[k%8]+12; s.on(nt); s.render(L,R,bpb*1.5); s.off(nt); s.render(L,R,bpb*2-(int)(bpb*1.5)); } s.render(L,R,bpb*8);}
    else if(n=="Ice Lead"||n=="Hollow Flute"||n=="Pan Breath"){ int mel[12]={69,72,74,76,74,72,69,67,69,71,72,69}; int len[12]={4,2,2,6,2,4,2,2,4,2,2,8};
      for(int k=0;k<12;k++){ s.on(mel[k],90); s.render(L,R,bpb*len[k]-bpb/2); s.off(mel[k]); s.render(L,R,bpb/2);} s.render(L,R,bpb*12);}
    else if(n=="Horn Stab"){ int ch[4][4]={{57,60,64,69},{53,57,60,65},{55,59,62,67},{52,56,59,64}};
      for(int c=0;c<4;c++){ for(int r=0;r<3;r++){ for(int x:ch[c]) s.on(x,100); s.render(L,R,bpb*1); for(int x:ch[c]) s.off(x); s.render(L,R,bpb*(r==2?2:1)); } s.render(L,R,bpb*1);} s.render(L,R,bpb*10);}
    else if(n.rfind("Pizz",0)==0||n=="Plucked Air"||n=="Mallet Tines"||n=="Digital Piano"||n=="Ring Bells"||n=="Harp Rain"||n=="Kalimba Drops"||n=="Celesta"||n=="Music Box"||n=="Steel Pan"||n=="Marimba Bar"||n=="Wire Pluck"||n=="Bell Piano"||n=="Ice Bells"){ int arp[16]={62,69,74,76, 59,66,71,74, 55,62,67,71, 57,64,69,73};
      for(int r=0;r<2;r++) for(int k=0;k<16;k++){ s.on(arp[k],80+20*(k%4==0)); s.render(L,R,bpb*2); s.off(arp[k]); } s.render(L,R,bpb*16);}
    else { int ch[4][4]={{50,57,64,69},{47,54,62,66},{43,50,57,62},{45,52,57,64}}; int len=16;
      for(int c=0;c<4;c++){ for(int x:ch[c]) s.on(x); s.render(L,R,bpb*len-bpb); for(int x:ch[c]) s.off(x); s.render(L,R,bpb);} s.render(L,R,bpb*24);}
    char fn[256]; snprintf(fn,sizeof fn,"%s/%02d_%s.wav",out.c_str(),++idx,n.c_str()); for(char* c=fn;*c;c++) if(*c==' ') *c='_';
    Hall h(3.2f); h.run(L,R,0.35f); wav(fn,L,R);
  }
  // Signature demo: Crystal Halo, slow original chord progression with a few held top notes.
  {
    Synthish s(16,presetMap(layrPresets()[0])); std::vector<float> L,R;
    const int bar=bpb*16;
    int ch[6][4]={{50,57,64,69},{47,54,62,69},{43,55,59,66},{45,52,57,64},{50,57,62,71},{43,50,59,66}};
    for(int c=0;c<6;c++){
      for(int x:ch[c]) s.on(x,96);
      s.render(L,R,bar); int top=ch[c][3]+12; s.on(top,84); s.render(L,R,bar-bpb*2); s.off(top);
      for(int x:ch[c]) s.off(x); s.render(L,R,bpb*2);
    }
    s.render(L,R,bar*2);
    std::vector<float> dl=L, dr=R; wav((out+"/demo_crystal_halo_dry.wav").c_str(),dl,dr,0.45f);
    Hall h(4.0f); h.run(L,R,0.45f); wav((out+"/demo_crystal_halo.wav").c_str(),L,R,0.45f);
  }
  // Pizzicato demo: Pizz Cascade, an original staccato ostinato + top line in a big reverb.
  for(const char* which: {"Pizz Cascade","Pizz Glass"}){
    const EnginePreset* pr=nullptr; for(auto& x: layrPresets()) if(std::string(x.name)==which) pr=&x;
    Synthish s(16,presetMap(*pr)); std::vector<float> L,R;
    const int st=44100*60/104/4/128; // 104 BPM 16ths
    int roots[8]={57,53,48,55, 57,53,50,52};
    int top[8][4]={{76,72,69,72},{77,72,69,72},{76,72,67,72},{74,71,67,71},{76,72,69,76},{77,74,69,74},{77,74,70,74},{76,71,68,71}};
    for(int rep=0;rep<2;rep++) for(int b=0;b<8;b++){
      int r=roots[b]; int low[8]={r,r+7,r+12,r+7, r+16-(b%2),r+12,r+7,r+12};
      for(int k=0;k<16;k++){
        s.on(low[k%8], (k%4==0)?100:80); if(k%4==0) s.on(top[b][k/4], 92);
        s.render(L,R,st/2); s.off(low[k%8]); if(k%4==0) s.off(top[b][k/4]); s.render(L,R,st-st/2);
      }
    }
    s.render(L,R,st*24);
    Hall h(4.5f); h.run(L,R,0.55f);
    std::string fn=out+"/demo_"+std::string(which)+".wav"; for(auto& c: fn) if(c==' ') c='_';
    wav(fn.c_str(),L,R,0.5f);
  }
  // Cost: one voice of the signature patch (4 partials + attack layers, 1 filter) and worst case.
  for(int cfg=0; cfg<2; cfg++){
    std::map<int,float> p = cfg==0 ? presetMap(layrPresets()[0]) : std::map<int,float>{};
    if(cfg==1){ for(int i=0;i<4;i++){ p[i*11+0]=0; p[i*11+3]=0.8f; p[i*11+4]=0.5f; p[i*11+9]=1.f; } p[44+1]=1; p[44+5]=4; }
    Synthish s(1,p); std::vector<float>L,R; s.on(60); s.render(L,R,4000);
    printf("1 voice (%s): %.1f ns/sample, chorus %.1f ns/sample\n", cfg==0?"Crystal Halo":"4 filtered saws + 2 attacks", s.ns/(s.blocks*128.0), s.post/(s.blocks*128.0)); }
}
