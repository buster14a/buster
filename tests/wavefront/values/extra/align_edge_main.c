#include <stdio.h>
struct AlignEdge
{
    long v[12];
};
long align_edge_args(struct AlignEdge s, long tail);
int main(void)
{
    struct AlignEdge s = { { 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 20 } };
    printf("%ld\n", align_edge_args(s, 5));
    return 0;
}
