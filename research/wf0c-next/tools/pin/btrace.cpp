// Every branch of a run: 8 bytes each, the branch's address (32 bits), and its target (31 bits) with the top bit for "taken" of a conditional one; bit 31 of the address marks an indirect one.
#include "pin.H"
#include <cstdio>
#include <stdint.h>
KNOB<std::string> KnobOut(KNOB_MODE_WRITEONCE, "pintool", "o", "btrace.out", "output");
static uint32_t buf[1 << 20]; static uint32_t n; static FILE* f;
static inline void put(uint32_t a, uint32_t b) { buf[n++] = a; buf[n++] = b; if (n == 1 << 20) { fwrite(buf, 4, n, f); n = 0; } }
static VOID Cond(ADDRINT pc, BOOL tk) { put((uint32_t)pc, (uint32_t)(tk != 0) << 31); }
static VOID Ind(ADDRINT pc, ADDRINT t) { put((uint32_t)pc | 0x80000000u, (uint32_t)t); }
static VOID Trace(TRACE tr, VOID*) { for (BBL q = TRACE_BblHead(tr); BBL_Valid(q); q = BBL_Next(q)) { INS i = BBL_InsTail(q);
    if (INS_IsRet(i)) continue;
    if (INS_IsCall(i)) { if (!INS_IsDirectControlFlow(i)) INS_InsertCall(i, IPOINT_BEFORE, (AFUNPTR)Ind, IARG_INST_PTR, IARG_BRANCH_TARGET_ADDR, IARG_END); continue; }
    if (INS_IsBranch(i)) { if (!INS_IsDirectControlFlow(i)) INS_InsertCall(i, IPOINT_BEFORE, (AFUNPTR)Ind, IARG_INST_PTR, IARG_BRANCH_TARGET_ADDR, IARG_END); else if (INS_HasFallThrough(i)) INS_InsertCall(i, IPOINT_BEFORE, (AFUNPTR)Cond, IARG_INST_PTR, IARG_BRANCH_TAKEN, IARG_END); } } }
static VOID Fini(INT32, VOID*) { fwrite(buf, 4, n, f); fclose(f); }
int main(int c, char** v) { if (PIN_Init(c, v)) return 2; f = fopen(KnobOut.Value().c_str(), "wb"); TRACE_AddInstrumentFunction(Trace, 0); PIN_AddFiniFunction(Fini, 0); PIN_StartProgram(); return 0; }
