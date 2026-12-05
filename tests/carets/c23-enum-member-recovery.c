#ifndef CORRECT_MEMBERS
struct Record {
    enum Incomplete [[deprecated]] { discarded } discarded_member;
    int preserved;
};
struct Record record;
_Static_assert(sizeof(struct Record) == 1, "");
int use_record(void) { return record.preserved + record.discarded_member + missing; }

#define REJECTED [[deprecated]]
union Complete {
    enum Existing { existing } first;
    enum Existing REJECTED { other } rejected_member;
    int retained;
};
union Complete complete;
_Static_assert(sizeof(union Complete) == 1, "");
int use_complete(void) { return complete.first + complete.retained + other; }

struct AtEnd { enum Last [[deprecated]] { last } };
int independent = unknown;

int block_members(void) {
    struct Outer {
        struct Nested { enum Local [[deprecated]] { local } removed; int kept; } field;
        enum Later [[deprecated]] { later } another;
        int saved;
    } value;
    return value.field.kept + value.saved + value.another + later;
}
#endif

struct Valid { enum [[maybe_unused]] Accepted { accepted } value; };
int valid_member(struct Valid *valid) { return valid->value; }
