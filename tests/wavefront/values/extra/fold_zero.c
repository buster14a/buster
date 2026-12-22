static int fr_z(int x) { return x + 7; }
int fr_zero_entry(int x) { return fr_z(x) + fr_z(x + 1); }
