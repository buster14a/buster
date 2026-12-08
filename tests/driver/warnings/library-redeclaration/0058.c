__attribute__((noreturn)) void abort(void);
void stop(void) { abort(); }
