extern int f __attribute__((alias("target"), weakref));
int f = 1;
int g = missing;
