// #4602: an unprototyped redeclaration of a library builtin after its prototype gets the declaration form, without the
// note a user-named function's gets; the builtin's earlier unprototyped declaration meeting a later prototype doesn't.
int abs(int);
int abs();
long labs();
long labs(long);
long labs();
long long llabs(long long);
long long llabs();
long long llabs(long long);
int mine(int);
int mine();
