void take_int(int);
void take_long(long);
extern int c;
int arr[] = {(long)0x100000000};
int r(void) { return (long)0x100000000; }
void f(void)
{
    int j;
    take_int((long)0x100000000);
    take_int(((long)0x100000000));
    take_int((long)(unsigned long)0x100000000);
    take_int((long)(0x100000000));
    take_int(c ? (long)0x100000000 : 0);
    take_int(c ? 0 : (long)0x100000000);
    take_int((c, (long)0x100000000));
    take_int(-(long)0x100000000);
    take_int((long)4294967296.0);
    take_int((unsigned)4294967295u);
    take_int((long)1);
    take_int(0x100000000);
    take_int((long)0x100000000 + 0);
    take_long(((__int128)1 << 64) + 3);
    j = (long)0x100000000;
    int i = (long)0x100000000;
    (void)i;
    (void)j;
}
