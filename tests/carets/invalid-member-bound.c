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
int first = 1, file_bound[(record).MISSING], discarded[missing_discarded];
int file_size = sizeof file_bound;
int next_declaration = missing_at_file_scope;

int local_typedef(void)
{
    typedef int Element[record.absent];
    Element retained;
    _Static_assert(sizeof retained == sizeof(int), "");
    return missing_after_typedef;
}

int inline_record(void)
{
    struct Container { struct Record nested; } container;
    struct Element { int value; } retained[container.nested.absent];
    struct Element later = {0};
    return retained[0].value + later.value + missing_after_tag;
}
#endif
