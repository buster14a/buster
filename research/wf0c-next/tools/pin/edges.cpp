// Every taken branch's and fall-through's count, for BOLT's text profile: FROM TO COUNT (addresses), by Pin.
#include "pin.H"
#include <cstdio>
#include <string>
#include <vector>
KNOB<std::string> KnobOut(KNOB_MODE_WRITEONCE, "pintool", "o", "edges.out", "output");
struct E { ADDRINT f, t; UINT64 c; }; static std::vector<E*> es;
struct IndE { ADDRINT f; struct { ADDRINT t; UINT64 c; } w[64]; }; static std::vector<IndE*> is;
static VOID PIN_FAST_ANALYSIS_CALL C(UINT64* c) { (*c)++; }
static VOID I(IndE* e, ADDRINT t) { for (int i = 0; i < 64; i++) { if (e->w[i].t == t || e->w[i].t == 0) { e->w[i].t = t; e->w[i].c++; return; } } }
static VOID Trace(TRACE tr, VOID*) { for (BBL b = TRACE_BblHead(tr); BBL_Valid(b); b = BBL_Next(b)) { INS q = BBL_InsTail(b); if (!INS_IsControlFlow(q) || INS_IsRet(q)) continue;
  if (INS_IsDirectControlFlow(q)) { E* e = new E(); e->f = INS_Address(q); e->t = INS_DirectControlFlowTargetAddress(q); e->c = 0; es.push_back(e); INS_InsertCall(q, IPOINT_TAKEN_BRANCH, (AFUNPTR)C, IARG_FAST_ANALYSIS_CALL, IARG_PTR, &e->c, IARG_END);
    if (INS_HasFallThrough(q)) { E* n = new E(); n->f = INS_Address(q); n->t = INS_NextAddress(q); n->c = 0; es.push_back(n); INS_InsertCall(q, IPOINT_AFTER, (AFUNPTR)C, IARG_FAST_ANALYSIS_CALL, IARG_PTR, &n->c, IARG_END); } }
  else if (INS_IsIndirectControlFlow(q)) { IndE* e = new IndE(); memset(e, 0, sizeof *e); e->f = INS_Address(q); is.push_back(e); INS_InsertCall(q, IPOINT_TAKEN_BRANCH, (AFUNPTR)I, IARG_PTR, e, IARG_BRANCH_TARGET_ADDR, IARG_END); } } }
static VOID Fini(INT32, VOID*) { FILE* o = fopen(KnobOut.Value().c_str(), "a"); for (size_t i = 0; i < es.size(); i++) if (es[i]->c) fprintf(o, "%lx %lx %lu\n", (long)es[i]->f, (long)es[i]->t, (long)es[i]->c); for (size_t i = 0; i < is.size(); i++) for (int j = 0; j < 64; j++) if (is[i]->w[j].c) fprintf(o, "%lx %lx %lu\n", (long)is[i]->f, (long)is[i]->w[j].t, (long)is[i]->w[j].c); fclose(o); }
int main(int c, char** v) { if (PIN_Init(c, v)) return 2; TRACE_AddInstrumentFunction(Trace, 0); PIN_AddFiniFunction(Fini, 0); PIN_StartProgram(); return 0; }
