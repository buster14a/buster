struct Record { int present; } record;

#ifdef VALID_ONLY
int fixed[sizeof record.present] = {2};
int function(void)
{
    int local[sizeof record.present] = {3};
    return fixed[0] + local[0];
}
#else
int braces[record.absent] = {0};
int empty[record.absent] = {};
int integer[record.absent] = 5;
int load[record.absent] = record.present;
int string[record.absent] = "str";
int address[record.absent] = &record.present;
int designated[record.absent] = { { [0] = 2 }, };
int missing[record.absent] = { unknown_element };
extern int external[record.absent] = 5;
extern int external_braces[record.absent] = {0};
extern int external_missing[record.absent] = unknown_external;
int bad[record.absent] = {1}, sibling = 4;
int file_check = sizeof sibling + unknown_file;

#define FIELD absent
#define DESIGNATED [0] = 2
#define LIST(value) { value }
#define PAREN(value) (value)
extern int source;
int macro_designation[record.FIELD] = LIST(DESIGNATED);
int macro_member[record.FIELD] = PAREN(record.present);
int macro_single[record.FIELD] = PAREN(source);

typedef int Surviving[missing_bound], Discarded;
Discarded different_type_failure[record.absent] = {4};

int function(void)
{
    int automatic[record.absent] = {2};
    static int statically_initialized[record.absent] = {3};
    extern int block_external[record.absent] = 5;
    extern int block_external_missing[record.absent] = unknown_block;
    return automatic[0] + sibling + unknown_body;
}
#endif
