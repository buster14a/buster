struct AlignEdge
{
    long v[12];
};
_Alignas(4096) int align_edge_page = 3;
long align_edge_args(struct AlignEdge s, long tail)
{
    _Alignas(64) char b[3];
    b[0] = (char)((unsigned long)b % 64u + (unsigned long)&align_edge_page % 4096u);
    return s.v[0] + s.v[11] + tail + b[0] + align_edge_page;
}
