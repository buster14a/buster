#define MOST __attribute__((preserve_most))
#define SAVED __attribute__((no_caller_saved_registers))
#define WITH_MOST __attribute__((no_caller_saved_registers, preserve_most))

typedef void SavedMost(void) WITH_MOST;
void compatible(void) WITH_MOST;
SavedMost *clean = compatible;

#ifndef VALID_ONLY
void prefixed(void) __attribute__((no_caller_saved_registers, preserve_most));
__attribute__((no_caller_saved_registers, preserve_all)) void all(void);
void none(void) __attribute__((no_caller_saved_registers, preserve_none));
__attribute__((preserve_most, no_caller_saved_registers)) void reversed(void);
SAVED void expanded(void) MOST;
void together(void) WITH_MOST;
void repeated(void) __attribute__((no_caller_saved_registers, preserve_all, no_caller_saved_registers));
void only_convention(void) __attribute__((preserve_most));
void only_registers(void) SAVED;

void (*to_plain_1)(void) = prefixed;
void (*to_plain_2)(void) = all;
void (*to_plain_3)(void) = none;
void (*to_plain_4)(void) = reversed;
void (*to_plain_5)(void) = expanded;
void (*to_plain_6)(void) = together;
void (*to_plain_7)(void) = repeated;
void (*to_plain_8)(void) = only_convention;
void (*to_plain_9)(void) = only_registers;

void pointer_chunk(SavedMost *aliased)
{
    void (*present)(void) __attribute__((no_caller_saved_registers, preserve_most));
    present = compatible;
    void (*to_plain_10)(void) = present;
    void (*to_plain_11)(void) = aliased;
}
#endif
