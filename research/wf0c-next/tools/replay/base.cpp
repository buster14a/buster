#include "tage.h"
int main(int c,char**v){ hinit(); FILE*f=fopen(v[1],"rb"); static uint32_t b[1<<20]; size_t n; uint64_t m=0,e=0; std::unordered_map<uint32_t,uint64_t> M; while((n=fread(b,4,1<<20,f))) for(size_t i=0;i<n;i+=2){ bool x=b[i]>>31? ind(b[i]&0x7fffffff,b[i+1]) : cond(b[i],b[i+1]>>31); m+=x; if(x)M[b[i]&0x7fffffff]++; e++; } printf("%lu events %.1fK mispredicted\n",e,m/1e3); }
