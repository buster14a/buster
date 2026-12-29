#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdint.h>
#include <vector>
#include <unordered_map>
#include <map>
#include <algorithm>
// L1I misses of a block trace: as it is, fully associative, larger, and with the executed bytes packed by heat
struct SA { int S,W; std::vector<uint64_t> t; std::vector<uint32_t> a; uint32_t c=0; uint64_t m=0; SA(int s,int w):S(s),W(w),t(s*w),a(s*w){} void go(uint64_t l){ int s=l%S; uint64_t*q=&t[s*W]; uint32_t*g=&a[s*W]; c++; int v=0; for(int i=0;i<W;i++){ if(q[i]==l+1){g[i]=c;return;} if(g[i]<g[v])v=i; } q[v]=l+1; g[v]=c; m++; } };
struct FA { int cap; std::unordered_map<uint64_t,std::pair<int,int>> d; std::vector<uint64_t> key; std::vector<int> nx,pv; int h,used=0; uint64_t m=0; FA(int c):cap(c),key(c+1),nx(c+1),pv(c+1){h=c; nx[h]=pv[h]=h;} void un(int i){nx[pv[i]]=nx[i];pv[nx[i]]=pv[i];} void fr(int i){nx[i]=nx[h];pv[i]=h;pv[nx[h]]=i;nx[h]=i;} void go(uint64_t l){ auto it=d.find(l); if(it!=d.end()){int i=it->second.first; un(i);fr(i);return;} m++; int i; if(used<cap)i=used++; else {i=pv[h]; un(i); d.erase(key[i]);} key[i]=l; d[l]={i,0}; fr(i);} };
int main(int c,char**v){ FILE*f=fopen(v[1],"rb"); fseek(f,0,2); size_t sz=ftell(f); rewind(f); uint32_t*b=(uint32_t*)malloc(sz); fread(b,1,sz,f); size_t n=sz/8;
 std::unordered_map<uint32_t,std::pair<uint32_t,uint64_t>> H; for(size_t i=0;i<n;i++){auto&h=H[b[2*i]]; h.first=b[2*i+1]; h.second++;}
 SA s(64,8), s16(64,16), s12(64,12); FA fa(512); for(size_t i=0;i<n;i++) for(uint64_t l=b[2*i]>>6,z=(b[2*i]+b[2*i+1]-1)>>6;l<=z;l++){ s.go(l); s16.go(l); s12.go(l); fa.go(l);} 
 printf("blocks %.1fM; misses: 32K 8-way %.0fK, fully associative %.0fK, 48K 12-way %.0fK, 64K 16-way %.0fK\n",n/1e6,s.m/1e3,fa.m/1e3,s12.m/1e3,s16.m/1e3);
 // compact: remove bytes never executed, keep the order
 std::vector<std::pair<uint32_t,uint32_t>> B; for(auto&k:H)B.push_back({k.first,k.second.first}); std::sort(B.begin(),B.end()); std::map<uint32_t,uint32_t> dummy; std::unordered_map<uint32_t,uint32_t> to; uint32_t at=0,end=0; for(auto&x:B){ uint32_t st=x.first; if(st<end){ to[st]=at-(end-st); if(st+x.second>end){at+=st+x.second-end; end=st+x.second;} } else { to[st]=at; at+=x.second; end=st+x.second; } }
 SA p(64,8); FA pf(512); for(size_t i=0;i<n;i++){ uint32_t a=to[b[2*i]]; for(uint64_t l=a>>6,z=(a+b[2*i+1]-1)>>6;l<=z;l++){p.go(l);pf.go(l);} } printf("  without the bytes that never run (%u KB): 8-way %.0fK, fully associative %.0fK\n",at/1024,p.m/1e3,pf.m/1e3);
 // hot part: how many bytes hold 90, 95, 99%% of the executed blocks' bytes
 std::vector<std::pair<uint64_t,uint32_t>> h; uint64_t tot=0; for(auto&k:H){h.push_back({k.second.second,k.second.first}); tot+=k.second.second*k.second.first;} std::sort(h.rbegin(),h.rend()); uint64_t a=0; uint32_t by=0; double q[]={.5,.8,.9,.95,.99}; int qi=0; for(auto&x:h){ a+=x.first*x.second; by+=x.second; while(qi<5&&a>=q[qi]*tot){printf("  %.0f%% of the bytes fetched: %u KB;",100*q[qi],by/1024);qi++;} } puts(""); }
