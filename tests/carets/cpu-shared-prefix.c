#ifndef VALID_CPU_PREFIX
#define UNKNOWN_CPU invented_processor
__attribute__((cpu_specific(UNKNOWN_CPU)))
int version_first(void), shared_object, version_last(void) __attribute__((cold));

#define UNKNOWN_DISPATCH __attribute__((cpu_dispatch(other_processor)))
UNKNOWN_DISPATCH void dispatcher_one(void), dispatcher_two(void), dispatcher_three(void);

__attribute__((cpu_specific(generic, generic)))
void duplicate_version_one(void), duplicate_version_two(void);
__attribute__((cpu_dispatch(generic, generic)))
void duplicate_dispatcher_one(void), duplicate_dispatcher_two(void);

int calls_after_errors(void)
{
    return version_first() + shared_object + version_last() + missing;
}
#endif

__attribute__((cpu_specific(generic))) int first(void) { return 1; }
__attribute__((cpu_specific(generic))) int second(void) { return 2; }
__attribute__((cpu_dispatch(generic))) int first(void), second(void);
int call_valid_versions(void) { return first() + second(); }
