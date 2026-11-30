#pragma clang diagnostic warning "-Wlogical-op-parentheses"
int bad_and(int x) { return x && (void)0 || 0; }
int bad_or(int x) { return x && 1 || (void)0; }
int bad_name(int x) { return x && 1 || missing; }
int later(int x) { return x && 1 || 0; }

#pragma clang diagnostic ignored "-Wlogical-op-parentheses"
int excluded(int x) { return x && 1 || 0; }
