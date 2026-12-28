// Dynamic instruction mix by role: calls and frames, stack traffic, loads of the engine's fields (by address range), register copies,
// compares and branches, vector work. pin -t mix.so -eng ADDR -engsz BYTES -o OUT -- PROGRAM ARGS
#include "pin.H"
#include <cstdio>
#include <map>
#include <string>
#include <stdint.h>
KNOB<std::string> KO(KNOB_MODE_WRITEONCE, "pintool", "o", "mix.out", "output");
KNOB<ADDRINT> KE(KNOB_MODE_WRITEONCE, "pintool", "eng", "0", "engine address"); KNOB<ADDRINT> KS(KNOB_MODE_WRITEONCE, "pintool", "engsz", "0", "engine size");
enum { CALLRET, PUSHPOP, STKLD, STKST, ENGLD8, ENGLD, ENGST, OTHLD, OTHST, MOVRR, LEA, CBR, JMP, CMPTEST, IMM, ALU, VEC, MASK, OTHER, NC };
static const char* N[NC] = {"call/ret", "push/pop", "stack load", "stack store", "engine field load, 8 bytes", "engine field load, less", "engine field store", "other load", "other store", "reg-reg mov", "lea", "cond branch", "jump", "cmp/test", "mov imm", "alu", "vector", "mask", "other"};
static UINT64 C[NC]; static UINT64 ptr8; static ADDRINT E0, E1; static UINT64 total;
static VOID PIN_FAST_ANALYSIS_CALL Inc(UINT64* c, UINT32 n) { *c += n; }
static VOID Ld(ADDRINT a, UINT32 sz) { if (a >= E0 && a < E1) { if (sz == 8) { C[ENGLD8]++; uint64_t v = *(uint64_t*)a; if (v > 0x100000 && v < 0x7fffffffffffull && (v >> 12) != 0) ptr8++; } else C[ENGLD]++; } else C[OTHLD]++; }
static VOID St(ADDRINT a, UINT32 sz) { if (a >= E0 && a < E1) C[ENGST]++; else C[OTHST]++; }
static VOID T(TRACE t, VOID*) {
    for (BBL b = TRACE_BblHead(t); BBL_Valid(b); b = BBL_Next(b)) { UINT32 k[NC] = {0};
        for (INS i = BBL_InsHead(b); INS_Valid(i); i = INS_Next(i)) {
            xed_iclass_enum_t c = (xed_iclass_enum_t)INS_Opcode(i); bool stk = false; bool r = INS_IsMemoryRead(i), w = INS_IsMemoryWrite(i); REG base = r || w ? INS_MemoryBaseReg(i) : REG_INVALID(); stk = base == REG_RSP || base == REG_RBP;
            if (INS_IsCall(i) || INS_IsRet(i)) k[CALLRET]++;
            else if (c == XED_ICLASS_PUSH || c == XED_ICLASS_POP) k[PUSHPOP]++;
            else if (INS_IsBranch(i)) { if (INS_HasFallThrough(i)) k[CBR]++; else k[JMP]++; }
            else if (r || w) {
                bool vec = INS_OperandCount(i) && INS_OperandIsReg(i, 0) && (REG_is_xmm_ymm_zmm(INS_OperandReg(i, 0)));
                if (!INS_IsStandardMemop(i)) k[VEC]++; else if (stk) { if (w) k[STKST]++; else k[STKLD]++; }
                else if (vec) k[VEC]++;
                else if (w) INS_InsertPredicatedCall(i, IPOINT_BEFORE, (AFUNPTR)St, IARG_MEMORYWRITE_EA, IARG_MEMORYWRITE_SIZE, IARG_END);
                else INS_InsertPredicatedCall(i, IPOINT_BEFORE, (AFUNPTR)Ld, IARG_MEMORYREAD_EA, IARG_MEMORYREAD_SIZE, IARG_END);
            }
            else if (c == XED_ICLASS_MOV) { if (INS_OperandCount(i) > 1 && INS_OperandIsImmediate(i, 1)) k[IMM]++; else k[MOVRR]++; }
            else if (c == XED_ICLASS_LEA) k[LEA]++;
            else if (c == XED_ICLASS_CMP || c == XED_ICLASS_TEST) k[CMPTEST]++;
            else { std::string m = INS_Mnemonic(i); if (m[0] == 'V') k[VEC]++; else if (m[0] == 'K') k[MASK]++; else k[ALU]++; }
        }
        BBL_InsertCall(b, IPOINT_ANYWHERE, (AFUNPTR)Inc, IARG_FAST_ANALYSIS_CALL, IARG_PTR, &total, IARG_UINT32, BBL_NumIns(b), IARG_END);
        for (int q = 0; q < NC; q++) if (k[q]) BBL_InsertCall(b, IPOINT_ANYWHERE, (AFUNPTR)Inc, IARG_FAST_ANALYSIS_CALL, IARG_PTR, &C[q], IARG_UINT32, k[q], IARG_END);
    }
}
static VOID F(INT32, VOID*) { FILE* f = fopen(KO.Value().c_str(), "w"); fprintf(f, "total\t%lu\n", (unsigned long)total); for (int i = 0; i < NC; i++) fprintf(f, "%s\t%lu\n", N[i], (unsigned long)C[i]); fprintf(f, "engine pointer loads\t%lu\n", (unsigned long)ptr8); fclose(f); }
int main(int c, char** v) { if (PIN_Init(c, v)) return 2; E0 = KE.Value(); E1 = E0 + KS.Value(); TRACE_AddInstrumentFunction(T, 0); PIN_AddFiniFunction(F, 0); PIN_StartProgram(); return 0; }
