int tr_x = 5;
int* tr_f(void) { static _Thread_local int* t[] = { &tr_x }; return t[0]; }
