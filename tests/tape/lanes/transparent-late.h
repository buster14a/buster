// A union a lane's units share, which one unit makes transparent by a typedef after the header (#4243): the mark is
// that unit's alone, and a later unit the header is replayed into must see the plain union again, passed by its own
// classes (an integer register) where the mark's first member would go in an SSE register.
union lane_late
{
    struct
    {
        float x;
        float y;
    } xy;
    struct
    {
        int a;
        int b;
    } ab;
};
