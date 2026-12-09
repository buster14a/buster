// #4627: a block's static function declaration is clang's error at its static keyword; the declaration is kept as one
// without a storage class, so calls through it keep their own diagnostics. The group's other declarators stay static.
int user(void) { static int mine(); return mine(1); }
int builtin(void) { static int abs(); return abs(1); }
int group(void) { static int count, other(int); count += 1; return other(1, 2) + count; }
int prior(int);
int linked(void) { static int prior(int); return prior(1, 2); }
