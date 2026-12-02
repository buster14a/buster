struct Record { int present; } record;

#ifdef VALID_ONLY
int accepted(struct Record value)
{
    typedef int Array[value.present];
    Array array;
    array[0] = 4;
    return array[0];
}
#else
#define MISSING absent
int first = 1, file_bound[(record).MISSING], bare, initialized = 4;
int file_size = sizeof file_bound;
int sibling_sizes = sizeof bare + sizeof initialized;
int member_first[record.absent], missing_second[missing_bound], discarded[missing_discarded];
int next_declaration = missing_at_file_scope;

int inline_record(void)
{
    struct Container { struct Record nested; } container;
    struct Element { int value; } retained[container.nested.absent], same_group = {1};
    struct Element later = {0};
    return retained[0].value + same_group.value + later.value + missing_after_tag;
}
#endif
