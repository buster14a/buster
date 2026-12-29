#if 1
int a = 1;
#elifndef FLAG
int b = 2;
#else
int c = 3;
#elifndef FLAG
int d = 4;
#endif
