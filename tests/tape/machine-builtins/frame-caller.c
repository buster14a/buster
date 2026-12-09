// __builtin_frame_address of a caller's frame leaves: the full pipeline doesn't make it (#4253).
void* f(void)
{
    return __builtin_frame_address(1);
}
