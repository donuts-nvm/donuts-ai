// Reproduz D1 e D2 de docs/donuts/INVENTARIO.md fora do simulador.
// Compilar e rodar: g++ -O2 -o /tmp/lrur docs/donuts/evidencias/lrur_logica_extraida.cc && /tmp/lrur
// Limite: é uma transcrição da lógica de seleção; a confirmação no simulador ainda é necessária.
// getReplacementIndex copied verbatim (logic) from donuts-nvm/donuts a749219 cache_set_lru.cc; state stubbed.
#include <cstdio>
#include <vector>
using U=unsigned; enum St{INV,S,M};
struct Set{ U A; std::vector<St> st; std::vector<unsigned char> lru; U thr; int ckpts=0; std::vector<int> tag;
 Set(U a,double t):A(a),st(a,INV),lru(a),thr((U)(t*(float)a)),tag(a,-1){for(U i=0;i<a;i++)lru[i]=i;}
 void mru(U x){for(U i=0;i<A;i++) if(lru[i]<lru[x]) lru[i]++; lru[x]=0;}
 bool valid(U i){return st[i]!=M;}
 U repl(){ U index=0,nm=0; unsigned char mb=0;
  for(U i=0;i<A;i++){ if(st[i]==INV){mru(i);return i;} if(lru[i]>mb&&valid(i)){index=i;mb=lru[i];} if(st[i]==M)nm++; }
  if(nm>=thr){ mb=A-1; for(U i=0;i<A;i++) if(lru[i]==mb){ for(auto&s:st) if(s==M)s=S; ckpts++; return i; } }
  mru(index); return index; }
 bool access(int t,bool w,int&dirtyEvict){ for(U i=0;i<A;i++) if(tag[i]==t&&st[i]!=INV){mru(i);if(w)st[i]=M;return true;}
  U v=repl(); if(st[v]==M){dirtyEvict++;} tag[v]=t; st[v]=w?M:S; return false;}
};
int main(){ {Set s(4,1.0); int d=0; s.access(1,1,d);s.access(2,1,d);s.access(3,1,d);s.access(4,0,d); // A,B,C dirty, D clean = MRU
  s.access(5,0,d); printf("case1: 3/4 dirty, only clean way is MRU -> dirty evictions=%d, ckpts=%d, tags=",d,s.ckpts); for(int t:s.tag)printf("%d ",t); puts("");}
 {Set s(4,1.0); int d=0; for(int t=1;t<=4;t++)s.access(t,1,d); s.access(5,0,d); printf("case2: after threshold commit, new block 5 has lru_bits=");
  for(U i=0;i<4;i++) if(s.tag[i]==5) printf("%d (0=MRU,3=LRU)",s.lru[i]); s.access(6,0,d); bool in=false; for(int t:s.tag) in|=t==5; printf("; after next miss block 5 resident=%d\n",in);} 
 {Set s(8,1.0); int d=0; unsigned r=1; long miss=0; for(int i=0;i<1000000;i++){ r=r*1103515245u+12345u; int t=(r>>16)%12; bool w=((r>>8)&7)<3; miss+=!s.access(t,w,d);} printf("random 8-way: misses=%ld ckpts=%d dirty evictions=%d\n",miss,s.ckpts,d);} }
