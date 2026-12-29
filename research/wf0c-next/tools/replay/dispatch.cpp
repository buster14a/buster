#include "tage.h"
// disp TRACE MODE: 0 as is, 1 one jump by the class, 2 shared expression start, kind asked behind the expression
static uint32_t* B; static size_t N; static uint64_t miss, dm; 
static inline uint32_t PC(size_t i){return B[2*i]&0x7fffffff;} static inline bool TK(size_t i){return B[2*i+1]>>31;} static inline bool IND(size_t i){return B[2*i]>>31;}
static void play(size_t i){ miss += IND(i)? ind(PC(i),B[2*i+1]) : cond(PC(i),TK(i)); }
static void c(uint32_t pc,bool t){ bool m=cond(pc,t); miss+=m; dm+=m; }
int main(int argc,char**v){ hinit(); FILE*f=fopen(v[1],"rb"); fseek(f,0,2); size_t sz=ftell(f); rewind(f); B=(uint32_t*)malloc(sz); fread(B,1,sz,f); N=sz/8; int mode=atoi(v[2]);
 const uint32_t lo=0x4a18c0,hi=0x4a257b,clo=0x4c8f50,chi=0x4c8f50+0x200; uint64_t K[12]={0},st=0; uint64_t p_a=0,p_b=0;
 size_t i=0; 
 // pending: where the kind is to be asked
 int pend=-1; 
 while(i<N){ uint32_t pc=PC(i); bool in=(pc>=lo&&pc<hi), inc=in||(pc>=clo&&pc<chi);
  if(pend>=0 && inc){ uint64_t b=dm; bool stmt=pend==0||pend==4; c(0x700010,stmt); if(!stmt) c(0x700020,pend==2); p_b+=dm-b; pend=-1; }
  if(mode==0||pc!=0x4a1e80){ play(i); i++; continue; }
  size_t j=i; int k=-1; 
  while(k<0){ uint32_t q=PC(j); bool t=TK(j); switch(q){ case 0x4a1e80: if(t)k=0; break; case 0x4a1e89: if(t)k=1; break; case 0x4a1e97: if(t)k=2; break; case 0x4a1ea1: if(!t)k=3; break; case 0x4a1e33: if(t)k=4; break; case 0x4a1e42: if(!t)k=5; break; case 0x4a1e0f: if(t)k=6; break; case 0x4a1e18: k=t?8:7; break; default: printf("odd %x\n",q); return 1; } j++; }
  st++;
  if(mode==1){ K[k]++; bool m=ind(0x700000,0x700100+k*0x34); miss+=m; dm+=m; i=j; continue; }
  // mode 2
  bool simple=false; size_t e=j;
  if(k==0){ // colon, typedef
    bool colon=PC(e)==0x4a1d6a&&TK(e); e++; bool ty=!colon&&PC(e)==0x4a1d8d&&TK(e); if(!colon)e++; if(colon)k=10; else if(ty)k=5+4+1+1;  if(k==0&&PC(e)==0x4a1da9&&!TK(e)) e++; }
  else if(k==4){ bool asr=PC(e)==0x4a238f&&TK(e); e++; if(asr)k=9; }
  K[k>11?11:k]++;
  bool common=k==0||k==2||k==3||k==4; uint64_t b=dm; 
  if(mode==3||mode==4){ int g=common?0:mode==4&&(k==9||k==7)?7:k; bool m=ind(0x700000,0x700100+g*0x34); miss+=m; dm+=m; }
  else if(mode==5){ c(0x700000,common); if(!common){ bool m=ind(0x700050,0x700100+k*0x34); miss+=m; dm+=m; } }
  else if(mode==6){ // } first, then the rest as a jump
    c(0x700000,k==1); if(k!=1){ bool m=ind(0x700050,0x700100+(common?0:k)*0x34); miss+=m; dm+=m; } }
  else c(0x700000,common); 
  if(!common&&mode==2){ // the rest asks as today: `}` first
    c(0x700030,k==1); if(k!=1){ c(0x700034,k==9); if(k!=9){ c(0x700038,k==5||k==11); if(k!=5&&k!=11){ c(0x70003c,k==6); if(k!=6) c(0x700040,k==7);} } } }
  p_a+=dm-b;
  if(common){ pend=k; if(k==3){ // its own look at what is returned
      while(PC(e)>=lo&&PC(e)<hi&&PC(e)!=0x4a1ef9&&PC(e)!=0x4a1fb2) e++;  if(PC(e)==0x4a1ef9||PC(e)==0x4a1fb2){ static const uint32_t q[]={0x4a5f62,0x4a5fac,0x4a5fc8,0x4a5ff2,0x4a6023,0x4a6037,0x4a6044,0x4a604b}; if(PC(e)==0x4a1ef9) for(int z=0;z<8;z++) miss+=cond(q[z],z==7); } }
    if(k==2){ e++; } }
  i=e; }
 printf("mode %d: %.1fK mispredicted; statements %.1fK, dispatch %.1fK (start %.1fK, behind %.1fK)\n",mode,miss/1e3,st/1e3,dm/1e3,p_a/1e3,p_b/1e3); if(mode){for(int k=0;k<12;k++)printf(" %d:%.1f",k,K[k]/1e3);puts("");} }
