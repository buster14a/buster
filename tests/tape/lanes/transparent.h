// A transparent union in a header a lane's units share (#4243): its mark, set where the union's definition ends, must
// reach each unit the lane replays the header into. Its first member travels in an SSE register, where the union's own
// classes are an integer register's: a lost mark changes every call's code.
struct lane_xy
{
    float x;
    float y;
};
struct lane_ab
{
    int a;
    int b;
};
union __attribute__((transparent_union)) lane_arg
{
    struct lane_xy xy;
    struct lane_ab ab;
};
long lane_take(union lane_arg arg);
long lane_vtake(int n, ...);
