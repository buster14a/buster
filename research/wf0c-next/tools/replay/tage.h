#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <map>
#include <unordered_map>
#include <string>
#include <vector>
#include <stdint.h>
typedef uint8_t UINT8; typedef int8_t INT8; typedef uint16_t UINT16; typedef uint32_t UINT32; typedef uint64_t UINT64; typedef uint64_t ADDRINT;
// ---- TAGE: a bimodal table and 14 tagged tables with geometric histories up to 1,000 branches; an ITTAGE-like table for indirects.
#define NT 14
static const int HL[NT] = {4, 6, 10, 16, 24, 36, 56, 84, 128, 192, 290, 430, 650, 1000};
struct TE { UINT16 tag; INT8 ctr; UINT8 u; }; static TE T[NT][8192]; static INT8 bim[65536];
struct IE { UINT32 tag; ADDRINT tgt; UINT8 c; }; static IE IT[NT / 2][4096]; static std::map<ADDRINT, ADDRINT> lastt;
static UINT8 gh[4096]; static UINT32 gp; // path/direction history bits
struct Fold { UINT32 v; int ol, cl; void upd(int nb, int ob) { v = (v << 1) | nb; v ^= ob << (ol % cl); v ^= v >> cl; v &= (1u << cl) - 1; } };
static Fold fi[NT], ft0[NT], ft1[NT]; static UINT32 tick; static int useAlt = 8; static UINT32 rnd = 12345;
static void hinit() { for (int i = 0; i < NT; i++) { fi[i].ol = HL[i]; fi[i].cl = 13; ft0[i].ol = HL[i]; ft0[i].cl = 12; ft1[i].ol = HL[i]; ft1[i].cl = 11; fi[i].v = ft0[i].v = ft1[i].v = 0; } }
static inline void push(int b) { gp = (gp + 1) & 4095; for (int i = 0; i < NT; i++) { int o = gh[(gp - HL[i]) & 4095]; fi[i].upd(b, o); ft0[i].upd(b, o); ft1[i].upd(b, o); } gh[gp] = b; }
static inline UINT32 ix(int i, UINT32 pc) { return (pc ^ (pc >> (13 - (i & 7))) ^ fi[i].v) & 8191; }
static inline UINT16 tg(int i, UINT32 pc) { return (pc ^ ft0[i].v ^ (ft1[i].v << 1)) & 0xfff; }
static bool cond(ADDRINT a, bool tk) {
    UINT32 pc = (UINT32)(a >> 0); pc ^= pc >> 15; UINT32 id[NT]; UINT16 tt[NT]; int hit = -1, alt = -1;
    for (int i = NT - 1; i >= 0; i--) { id[i] = ix(i, pc); tt[i] = tg(i, pc); if (T[i][id[i]].tag == tt[i] + 1) { if (hit < 0) hit = i; else if (alt < 0) { alt = i; break; } } }
    UINT32 bi = pc & 65535; bool bp = bim[bi] >= 0, ap = alt >= 0 ? T[alt][id[alt]].ctr >= 0 : bp, p; TE* h = hit >= 0 ? &T[hit][id[hit]] : 0;
    bool weak = h && (h->ctr == 0 || h->ctr == -1) && h->u == 0; p = h ? ((weak && useAlt >= 8) ? ap : h->ctr >= 0) : bp;
    if (h && weak && (h->ctr >= 0) != ap) { if (ap == tk) { if (useAlt < 15) useAlt++; } else if (useAlt > 0) useAlt--; }
    bool mis = p != tk;
    if (h) { bool hp = h->ctr >= 0; if (hp != ap) { if (hp == tk) { if (h->u < 3) h->u++; } else if (h->u) h->u--; } if (tk) { if (h->ctr < 3) h->ctr++; } else if (h->ctr > -4) h->ctr--; if (h->u == 0) { if (alt >= 0) { TE* q = &T[alt][id[alt]]; if (tk) { if (q->ctr < 3) q->ctr++; } else if (q->ctr > -4) q->ctr--; } else { if (tk) { if (bim[bi] < 1) bim[bi]++; } else if (bim[bi] > -2) bim[bi]--; } } }
    else { if (tk) { if (bim[bi] < 1) bim[bi]++; } else if (bim[bi] > -2) bim[bi]--; }
    if (mis && hit < NT - 1) { rnd = rnd * 1103515245 + 12345; int st = hit + 1 + ((rnd >> 16) & 3 ? 0 : 1); int al = 0, pen = 0; for (int i = st; i < NT; i++) { TE* q = &T[i][id[i]]; if (q->u == 0) { q->tag = tt[i] + 1; q->ctr = tk ? 0 : -1; if (++al == 2) break; i++; } else pen++; } tick += pen; if (pen == 0 && tick) tick--; if (tick > 1024) { for (int i = 0; i < NT; i++) for (int j = 0; j < 8192; j++) T[i][j].u >>= 1; tick = 0; } }
    push(tk); return mis;
}
static bool ind(ADDRINT a, ADDRINT t) {
    UINT32 pc = (UINT32)a; pc ^= pc >> 15; int hit = -1; UINT32 id[NT / 2]; UINT32 tt[NT / 2];
    for (int i = 0; i < NT / 2; i++) { int k = i * 2; id[i] = (pc ^ (pc >> 5) ^ fi[k].v) & 4095; tt[i] = ((pc ^ ft0[k].v) << 1) | 1; if (IT[i][id[i]].tag == tt[i]) hit = i; }
    ADDRINT p = hit >= 0 ? IT[hit][id[hit]].tgt : lastt[a]; bool mis = p != t; if (hit >= 0) { IE* q = &IT[hit][id[hit]]; if (mis) { if (q->c) q->c--; else q->tgt = t; } else if (q->c < 3) q->c++; }
    if (mis) for (int i = hit + 1; i < NT / 2; i++) { IE* q = &IT[i][id[i]]; if (q->c == 0) { q->tag = tt[i]; q->tgt = t; q->c = 1; break; } else q->c--; }
    lastt[a] = t; push((t >> 2) & 1); push((t >> 4) & 1); push((t >> 6) & 1); return mis;
}
