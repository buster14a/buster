// __builtin_frame_address of a level that isn't a constant is clang's error (#4253).
void* f(unsigned n)
{
    return __builtin_frame_address(n);
}
