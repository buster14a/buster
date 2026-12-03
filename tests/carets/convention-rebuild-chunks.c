#define SAVED __attribute__((no_caller_saved_registers))
#define MOST __attribute__((preserve_most))

#ifdef MACROS_ONLY
MOST void before(void) SAVED;
SAVED void after(void) MOST;
void (*to_plain_before)(void) = before;
void (*to_plain_after)(void) = after;
#else
SAVED void compatible(void) MOST;
void (*matching)(void) __attribute__((no_caller_saved_registers, preserve_most)) = compatible;
MOST void (*SAVED matching_pointer)(void) = compatible;
void (SAVED *MOST matching_group)(void) = compatible;

#ifdef USE_C23
SAVED void matching_chunk(void) [[clang::preserve_most]];
[[clang::preserve_most]] void matching_prefix(void) SAVED;
void (*compatible_chunk)(void) __attribute__((no_caller_saved_registers, preserve_most)) = matching_chunk;
void (*compatible_prefix)(void) __attribute__((no_caller_saved_registers, preserve_most)) = matching_prefix;
#endif

#ifndef VALID_ONLY
MOST void before_rebuild(void) SAVED;
SAVED void after_rebuild(void) MOST;
void __attribute__((no_caller_saved_registers, ms_abi)) other_convention(void);

void pointer_chunks(void)
{
    void (__attribute__((no_caller_saved_registers, preserve_all)) *group)(void);
    void (*__attribute__((no_caller_saved_registers, preserve_most)) pointer)(void);
    void (SAVED *MOST kept_pointer_macro)(void);
    void (MOST *SAVED removed_group_macro)(void);
    void (*SAVED removed_suffix_macro)(void) MOST;
    void (*MOST kept_pointer)(void) SAVED;
    SAVED void ((MOST *kept_nested))(void);
    MOST void ((SAVED *removed_nested))(void);
    void (*to_plain_group)(void) = group;
    void (*to_plain_pointer)(void) = pointer;
    void (*to_plain_kept_pointer_macro)(void) = kept_pointer_macro;
    void (*to_plain_removed_group_macro)(void) = removed_group_macro;
    void (*to_plain_removed_suffix_macro)(void) = removed_suffix_macro;
    void (*to_plain_kept_pointer)(void) = kept_pointer;
    void (*to_plain_kept_nested)(void) = kept_nested;
    void (*to_plain_removed_nested)(void) = removed_nested;
}

void (*to_plain_before)(void) = before_rebuild;
void (*to_plain_after)(void) = after_rebuild;
void (*to_plain_other)(void) = other_convention;

#ifdef USE_C23
#define STANDARD_SAVED [[gnu::no_caller_saved_registers]]
SAVED void native_chunk(void) [[clang::preserve_most]];
[[clang::preserve_most]] void whole_type(void) SAVED;
STANDARD_SAVED void rebuilt_whole_type(void) MOST;
MOST void ignored_chunk(void) STANDARD_SAVED;
void (*to_plain_native)(void) = native_chunk;
void (*to_plain_whole)(void) = whole_type;
void (*to_plain_rebuilt_whole)(void) = rebuilt_whole_type;
void (*to_plain_ignored)(void) = ignored_chunk;
#endif
#endif
#endif
