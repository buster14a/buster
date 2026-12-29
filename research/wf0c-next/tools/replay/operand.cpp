#include "tage.h"
// oper TRACE MODE: how an operand starts. 0 as is, 1 one jump by the token and the one behind it, 2 the same and what comes behind a member by one jump, 3 the first alone decides ident/int (branch), then a jump by the next token
static uint32_t* B; static size_t N; static uint64_t miss, dm; static std::vector<bool> skip;
static inline uint32_t PC(size_t i){return B[2*i]&0x7fffffff;} static inline bool TK(size_t i){return B[2*i+1]>>31;} static inline bool IND(size_t i){return B[2*i]>>31;}
static void play(size_t i){ miss += IND(i)? ind(PC(i),B[2*i+1]) : cond(PC(i),TK(i)); }
static void J(uint32_t pc,int k){ bool m=ind(pc,0x700100+k*0x34); miss+=m; dm+=m; } static void c(uint32_t pc,bool t){ bool m=cond(pc,t); miss+=m; dm+=m; }
int main(int argc,char**v){ hinit(); FILE*f=fopen(v[1],"rb"); fseek(f,0,2); size_t sz=ftell(f); rewind(f); B=(uint32_t*)malloc(sz); fread(B,1,sz,f); N=sz/8; int mode=atoi(v[2]); skip.resize(N+8); uint64_t K[9]={0},n=0;
 std::unordered_map<uint32_t,int> cnt;
 for(size_t i=0;i<N;i++){ uint32_t pc=PC(i); if(skip[i])continue; if(mode==0){play(i);continue;}
  if(pc==0x4a5fc8){ int k; n++; if(!TK(i)){ // ident or int
     if(PC(i+1)!=0x4a5ff2){printf("odd1 %x\n",PC(i+1));return 1;} if(TK(i+1)){k=2;skip[i+1]=1;}
     else { skip[i+1]=1; size_t j=i+2; while(PC(j)!=0x4a6037)j++; if(!TK(j))k=0; else { size_t q=j+1; if(PC(q)!=0x4a6450){printf("odd2 %x\n",PC(q));return 1;} k=TK(q)?1:3; skip[q]=1; } skip[j]=1; } }
   else { if(PC(i+1)!=0x4a60db){printf("odd3\n");return 1;} skip[i+1]=1; if(TK(i+1))k=4; else { skip[i+2]=1; if(TK(i+2))k=7; else { skip[i+3]=1; k=TK(i+3)?6:5; } } }
   int t=0; if(mode>=5&&k==0){ size_t j=i+1; size_t s1=0,s2=0,s3=0,s4=0; while(PC(j)!=0x4a604b)j++; s1=j; if(TK(j))t=1; else { j++; while(PC(j)!=0x4a606a)j++; s2=j; if(TK(j))t=2; else { while(PC(j)!=0x4a6184)j++; s3=j; if(!TK(j))t=3; else { j++; while(PC(j)!=0x4a62a8)j++; s4=j; t=TK(j)?4:1; } } }
     if(t==3||t==4){skip[s1]=1;} if(t!=2&&s2)skip[s2]=1; if(s3)skip[s3]=1; if(s4)skip[s4]=1; if(t==2)skip[s2]=1; }
   K[k]++; 
   if(mode==3){ c(0x700000,k<=3); if(k<=3)J(0x700010,k); else J(0x700020,k); }
   else if(mode==4){ c(0x700000,k==4||k==5||k>5); if(k>3)J(0x700020,k); else { c(0x700030,k==0); if(k)J(0x700040,k);} }
   else if(mode==5) J(0x700000,k==0?10+t:k); else if(mode==6){ J(0x700000,k); if(k==0) J(0x700080,10+t);} else J(0x700000,k); continue; }
  if(mode==2&&pc==0x4a6441){ int k=!TK(i)?0:0; if(TK(i)){play(i);continue;} } 
  play(i); }
 printf("mode %d: %.1fK mispredicted, at operands' starts %.1fK of %.1fK |",mode,miss/1e3,dm/1e3,n/1e3); for(int k=0;k<8;k++)printf(" %d:%.1f",k,K[k]/1e3); puts(""); }
