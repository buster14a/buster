// inside.cpp: a Pin tool. Counts the instructions of a run, and those that run while one of the functions named by -f is on the stack.
//   pin -t inside.so -f wf_lower_function -o OUT -- PROGRAM ...
#include "pin.H"
#include <fstream>
#include <iostream>
#include <set>
#include <string>
static KNOB<std::string> knob_f(KNOB_MODE_APPEND, "pintool", "f", "", "a function whose calls are counted with all that they call");
static KNOB<std::string> knob_o(KNOB_MODE_WRITEONCE, "pintool", "o", "inside.out", "output, appended to");
static UINT64 total, inside, calls;
static ADDRINT entry_sp; // the stack pointer at the outermost call's entry, 0 outside
static std::set<ADDRINT> entries;
static VOID PIN_FAST_ANALYSIS_CALL block(UINT32 n) { total += n; inside += entry_sp != 0 ? n : 0; }
static VOID PIN_FAST_ANALYSIS_CALL enter(ADDRINT sp) { calls += entry_sp == 0; entry_sp = entry_sp == 0 ? sp : entry_sp; }
// The outermost call ends with the return that pops its own return address, also when it left by a tail call.
static VOID PIN_FAST_ANALYSIS_CALL leave(ADDRINT sp) { entry_sp = sp == entry_sp ? 0 : entry_sp; }
static VOID image(IMG img, VOID*)
{
    for (UINT32 i = 0; i < knob_f.NumberOfValues(); i += 1)
    {
        for (SYM s = IMG_RegsymHead(img); SYM_Valid(s); s = SYM_Next(s))
        {
            if (SYM_Name(s) == knob_f.Value(i)) entries.insert(SYM_Address(s));
        }
    }
}
static VOID trace(TRACE t, VOID*)
{
    for (BBL b = TRACE_BblHead(t); BBL_Valid(b); b = BBL_Next(b))
    {
        for (INS n = BBL_InsHead(b); INS_Valid(n); n = INS_Next(n))
        {
            if (entries.count(INS_Address(n))) INS_InsertCall(n, IPOINT_BEFORE, (AFUNPTR)enter, IARG_FAST_ANALYSIS_CALL, IARG_REG_VALUE, REG_STACK_PTR, IARG_CALL_ORDER, CALL_ORDER_FIRST, IARG_END);
            if (INS_IsRet(n)) INS_InsertCall(n, IPOINT_BEFORE, (AFUNPTR)leave, IARG_FAST_ANALYSIS_CALL, IARG_REG_VALUE, REG_STACK_PTR, IARG_CALL_ORDER, CALL_ORDER_LAST, IARG_END);
        }
        BBL_InsertCall(b, IPOINT_BEFORE, (AFUNPTR)block, IARG_FAST_ANALYSIS_CALL, IARG_UINT32, BBL_NumIns(b), IARG_CALL_ORDER, CALL_ORDER_LAST, IARG_END);
    }
}
static VOID fini(INT32, VOID*)
{
    std::ofstream o(knob_o.Value().c_str(), std::ios::app);
    o << total << " " << inside << " " << calls << " " << entries.size() << "\n";
}
int main(int argc, char** argv)
{
    PIN_InitSymbols();
    if (PIN_Init(argc, argv)) return 1;
    IMG_AddInstrumentFunction(image, 0);
    TRACE_AddInstrumentFunction(trace, 0);
    PIN_AddFiniFunction(fini, 0);
    PIN_StartProgram();
    return 0;
}
