void take_long(long);
void f(void)
{
    take_long(~(unsigned __int128)0);
    long y = (__int128)0x7fffffffffffffffLL + 1;
    long z = ((__int128)1 << 63);
    int w = ~(unsigned __int128)0 >> 1;
    (void)y;
    (void)z;
    (void)w;
    take_long(((__int128)1 << 64) + 3);
}
