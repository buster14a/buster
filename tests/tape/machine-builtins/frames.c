// The frame's builtins (#4253): __builtin_frame_address(0), __builtin_return_address(0) and __builtin_thread_pointer,
// compared where the values are the ABI's: a frame's saved rbp is its caller's frame address, the return address lies
// within the caller's code, and the thread pointer is the word at its own address.
static unsigned long h;
static void mix(long v)
{
    h = (h ^ (unsigned long)v) * 1099511628211UL;
}
static __attribute__((noinline)) void* inner(void** frames)
{
    frames[0] = __builtin_frame_address(0);
    frames[1] = *(void**)frames[0];
    frames[2] = *(void**)frames[1];
    return __builtin_return_address(0);
}
static __attribute__((noinline)) void* middle(void** frames, void** own)
{
    *own = __builtin_frame_address(0);
    void* const back = inner(frames);
    // (After the call, so that it is no tail call: its return address is this function's.)
    mix(back != 0);
    return back;
}
long run(long n)
{
    void* frames[3];
    void* own = 0;
    void* here = __builtin_frame_address(0);
    void* back = middle(frames, &own);
    mix(frames[1] == own);
    mix(frames[2] == here);
    mix((char*)frames[0] < (char*)frames[1] && (char*)frames[1] < (char*)frames[2]);
    mix((char*)back > (char*)(void*)middle && (char*)back < (char*)(void*)middle + 4096);
    void* tp = __builtin_thread_pointer();
    mix(*(void**)tp == tp);
    mix(n);
    return (long)(h >> 1);
}
