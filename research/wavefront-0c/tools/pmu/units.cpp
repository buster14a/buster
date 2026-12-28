// Instructions between the entries of one function (one line a call): the cost of each unit of a batch.
#include "pin.H"
#include <cstdio>
#include <string>
#include <vector>
KNOB<std::string> KO(KNOB_MODE_WRITEONCE, "pintool", "o", "units.out", "output"); KNOB<std::string> KF(KNOB_MODE_WRITEONCE, "pintool", "fn", "wf_compile_unit_pooled_ex", "function");
static UINT64 n; static std::vector<UINT64> v; static ADDRINT A;
static VOID PIN_FAST_ANALYSIS_CALL Inc(UINT32 k) { n += k; }
static VOID Mark() { v.push_back(n); }
static VOID Img(IMG i, VOID*) { if (IMG_IsMainExecutable(i)) for (SYM s = IMG_RegsymHead(i); SYM_Valid(s); s = SYM_Next(s)) if (SYM_Name(s) == KF.Value()) A = SYM_Address(s); }
static VOID T(TRACE t, VOID*) { for (BBL b = TRACE_BblHead(t); BBL_Valid(b); b = BBL_Next(b)) { if (BBL_Address(b) == A) BBL_InsertCall(b, IPOINT_BEFORE, (AFUNPTR)Mark, IARG_END); BBL_InsertCall(b, IPOINT_ANYWHERE, (AFUNPTR)Inc, IARG_FAST_ANALYSIS_CALL, IARG_UINT32, BBL_NumIns(b), IARG_END); } }
static VOID F(INT32, VOID*) { v.push_back(n); FILE* f = fopen(KO.Value().c_str(), "w"); for (size_t i = 0; i + 1 < v.size(); i++) fprintf(f, "%lu\n", (unsigned long)(v[i + 1] - v[i])); fclose(f); }
int main(int c, char** a) { PIN_InitSymbols(); if (PIN_Init(c, a)) return 2; IMG_AddInstrumentFunction(Img, 0); TRACE_AddInstrumentFunction(T, 0); PIN_AddFiniFunction(F, 0); PIN_StartProgram(); return 0; }
