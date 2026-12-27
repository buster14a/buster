#include <stdio.h>
int sl_tu1(int x);
int sl_tu2(int x);
int sl_tu3(int x);
int sl_warm_iso(void);
int slh_plain(int x);
int main(void) { printf("%d %d %d %d %d\n", sl_tu1(5), sl_tu2(5), sl_tu3(5), sl_warm_iso(), slh_plain(5)); return 0; }
