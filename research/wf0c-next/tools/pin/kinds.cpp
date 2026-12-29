// Books what the model of pmu.cpp counts to the kind of the last line that wf_dbg_mark(text, length) named, by block: "kind address instructions mispredictions misses".
// A software PMU for one process under Intel Pin: exact retired instructions, branches, loads and stores by block, and
// modelled branch mispredicts (a TAGE of Zen 5's order of size), L1I (32 KiB, 8 ways), L1D (48 KiB, 12 ways) and L2 (1 MiB,
// 16 ways) misses. Counts of instructions are exact; the rest is a model, to compare two builds of one program.
//   pin -t pmu.so -model 1 -o OUT -- PROGRAM ARGS
// OUT has one line a block: address, instructions, executions, mispredicts, L1I misses, L1D misses, L2 misses.
#include "pin.H"
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include <stdint.h>
KNOB<std::string> KnobOut(KNOB_MODE_WRITEONCE, "pintool", "o", "pmu.out", "output");
KNOB<int> KnobModel(KNOB_MODE_WRITEONCE, "pintool", "model", "1", "0: instruction counts alone");
struct Blk { ADDRINT a; UINT32 id; UINT32 n; UINT32 nl, ns, nb; UINT64 c, bm, im, dm, l2; };
static std::vector<Blk*> blks; static std::map<std::pair<ADDRINT, UINT32>, Blk*> by;
// ---- caches (LRU by age)
template <int SETS, int WAYS> struct Cache { UINT64 t[SETS][WAYS]; UINT32 age[SETS][WAYS]; UINT32 clk; Cache() { memset(this, 0, sizeof *this); }
    inline bool hit(UINT64 line) { UINT32 s = line % SETS; UINT64* q = t[s]; clk++; int v = 0; UINT32 o = 0xffffffffu; for (int i = 0; i < WAYS; i++) { if (q[i] == line + 1) { age[s][i] = clk; return true; } if (age[s][i] < o) { o = age[s][i]; v = i; } } q[v] = line + 1; age[s][v] = clk; return false; } };
static Cache<64, 8> L1I; static Cache<64, 12> L1D; static Cache<1024, 16> L2;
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
struct Cost { UINT64 n, bm, im; }; static std::map<std::string, int> kinds; static std::vector<std::string> names; static std::vector<UINT64> calls; static std::vector<std::vector<Cost> > costs; static int cur = 0; static std::map<Blk*, UINT32> num; static std::vector<Blk*> order;
static VOID Mark(ADDRINT t, UINT32 n) { const char* p = (const char*)t; std::string k; if (n && p[0] == '#') { UINT32 i = 1; while (i < n && (p[i] == ' ' || p[i] == '\t')) i++; while (i < n && p[i] >= 'a' && p[i] <= 'z') k += p[i++]; } else k = "text"; std::map<std::string, int>::iterator f = kinds.find(k); if (f == kinds.end()) { kinds[k] = (int)names.size(); cur = (int)names.size(); names.push_back(k); calls.push_back(0); costs.push_back(std::vector<Cost>()); } else cur = f->second; calls[cur]++; }
static Cost& at(Blk* b) { std::vector<Cost>& v = costs[cur]; UINT32 i = b->id; if (v.size() <= i) { Cost z = {0, 0, 0}; v.resize(i + 4096, z); } return v[i]; }
static ADDRINT rs[64]; static UINT32 rp;
static VOID PIN_FAST_ANALYSIS_CALL C0(Blk* b) { b->c++; }
static VOID C1(Blk* b) { b->c++; Cost& q = at(b); q.n += b->n; UINT64 e = 0; for (UINT64 l = b->a >> 6, z = (b->a + b->l2 * 0 + b->nb) >> 6; l <= z; l++) if (!L1I.hit(l)) { e++; (void)L2.hit(l); } b->im += e; q.im += e; }
static VOID Mem(Blk* b, ADDRINT a, UINT32 n) { for (UINT64 l = a >> 6, z = (a + n - 1) >> 6; l <= z; l++) if (!L1D.hit(l)) { b->dm++; if (!L2.hit(l)) b->l2++; } }
static VOID Cond(Blk* b, ADDRINT pc, BOOL tk) { bool m = cond(pc, tk); b->bm += m; at(b).bm += m; }
static VOID Ind(Blk* b, ADDRINT pc, ADDRINT t) { bool m = ind(pc, t); b->bm += m; at(b).bm += m; }
static VOID IndCall(Blk* b, ADDRINT pc, ADDRINT t, ADDRINT nx) { bool m = ind(pc, t); b->bm += m; at(b).bm += m; rs[rp++ & 63] = nx; }
static VOID Call(ADDRINT nx) { rs[rp++ & 63] = nx; }
static VOID Ret(Blk* b, ADDRINT t) { bool m = rs[--rp & 63] != t; b->bm += m; at(b).bm += m; }
static VOID Trace(TRACE tr, VOID*) {
    for (BBL q = TRACE_BblHead(tr); BBL_Valid(q); q = BBL_Next(q)) {
        std::pair<ADDRINT, UINT32> k(BBL_Address(q), BBL_NumIns(q)); Blk*& b = by[k];
        if (!b) { b = new Blk(); memset(b, 0, sizeof *b); b->a = k.first; b->n = k.second; b->nb = BBL_Size(q) - 1; blks.push_back(b); b->id = (UINT32)order.size(); order.push_back(b); for (INS i = BBL_InsHead(q); INS_Valid(i); i = INS_Next(i)) { b->nl += INS_IsMemoryRead(i); b->ns += INS_IsMemoryWrite(i); } }
        if (!KnobModel.Value()) { BBL_InsertCall(q, IPOINT_ANYWHERE, (AFUNPTR)C0, IARG_FAST_ANALYSIS_CALL, IARG_PTR, b, IARG_END); continue; }
        BBL_InsertCall(q, IPOINT_BEFORE, (AFUNPTR)C1, IARG_PTR, b, IARG_END);
        for (INS i = BBL_InsHead(q); INS_Valid(i); i = INS_Next(i)) {
            if (INS_IsStandardMemop(i)) for (UINT32 m = 0; m < INS_MemoryOperandCount(i); m++) INS_InsertPredicatedCall(i, IPOINT_BEFORE, (AFUNPTR)Mem, IARG_PTR, b, IARG_MEMORYOP_EA, m, IARG_UINT32, (UINT32)INS_MemoryOperandSize(i, m), IARG_END);
            if (INS_IsRet(i)) INS_InsertCall(i, IPOINT_BEFORE, (AFUNPTR)Ret, IARG_PTR, b, IARG_BRANCH_TARGET_ADDR, IARG_END);
            else if (INS_IsCall(i)) { if (INS_IsDirectControlFlow(i)) INS_InsertCall(i, IPOINT_BEFORE, (AFUNPTR)Call, IARG_ADDRINT, INS_NextAddress(i), IARG_END); else INS_InsertCall(i, IPOINT_BEFORE, (AFUNPTR)IndCall, IARG_PTR, b, IARG_INST_PTR, IARG_BRANCH_TARGET_ADDR, IARG_ADDRINT, INS_NextAddress(i), IARG_END); }
            else if (INS_IsBranch(i)) { if (!INS_IsDirectControlFlow(i)) INS_InsertCall(i, IPOINT_BEFORE, (AFUNPTR)Ind, IARG_PTR, b, IARG_INST_PTR, IARG_BRANCH_TARGET_ADDR, IARG_END); else if (INS_HasFallThrough(i)) INS_InsertCall(i, IPOINT_BEFORE, (AFUNPTR)Cond, IARG_PTR, b, IARG_INST_PTR, IARG_BRANCH_TAKEN, IARG_END); }
        }
    }
}
static VOID Fini(INT32, VOID*) { FILE* f = fopen(KnobOut.Value().c_str(), "w"); for (size_t k = 0; k < names.size(); k++) { fprintf(f, "K %s %lu\n", names[k].empty() ? "?" : names[k].c_str(), (unsigned long)calls[k]); for (size_t i = 0; i < costs[k].size(); i++) if (costs[k][i].n) fprintf(f, "%lx %lu %lu %lu\n", (unsigned long)order[i]->a, (unsigned long)costs[k][i].n, (unsigned long)costs[k][i].bm, (unsigned long)costs[k][i].im); } fclose(f); }
static VOID Img(IMG img, VOID*) { RTN r = RTN_FindByName(img, "wf_dbg_mark"); if (RTN_Valid(r)) { RTN_Open(r); RTN_InsertCall(r, IPOINT_BEFORE, (AFUNPTR)Mark, IARG_FUNCARG_ENTRYPOINT_VALUE, 0, IARG_FUNCARG_ENTRYPOINT_VALUE, 1, IARG_END); RTN_Close(r); } }
int main(int c, char** v) { hinit(); names.push_back("start"); calls.push_back(1); costs.push_back(std::vector<Cost>()); PIN_InitSymbols(); if (PIN_Init(c, v)) return 2; TRACE_AddInstrumentFunction(Trace, 0); PIN_AddFiniFunction(Fini, 0); IMG_AddInstrumentFunction(Img, 0); PIN_StartProgram(); return 0; }
