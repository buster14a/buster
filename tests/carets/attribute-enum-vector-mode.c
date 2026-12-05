#define MODE(name) __attribute__((mode(name)))

#ifndef VALID_ONLY
enum MODE(V2SI) Before { BeforeValue };
enum After { AfterValue } MODE(V2SI);
enum WithDeclarators { DeclaratorValue } __attribute__((mode(V2HI))) first, second;
enum UnknownFirst { UnknownFirstValue } __attribute__((unrecognized, mode(V2SI)));
enum UnknownLast { UnknownLastValue } __attribute__((mode(V2SI), unrecognized));

_Static_assert(sizeof(enum Before) == sizeof(int), "rejected pre-body mode preserves layout");
_Static_assert(sizeof(enum WithDeclarators) == sizeof(int), "rejected post-body mode preserves layout");

int check_block_scope(void)
{
    enum Local { LocalValue } __attribute__((mode(V2SI)));
    return BeforeValue + AfterValue + DeclaratorValue + UnknownFirstValue + UnknownLastValue + LocalValue + unbound;
}
#endif

enum MODE(QI) SmallBefore { SmallBeforeValue };
enum SmallAfter { SmallAfterValue } MODE(QI);
_Static_assert(sizeof(enum SmallBefore) == 1 && sizeof(enum SmallAfter) == 1, "accepted scalar modes keep their layout");

int vector_object __attribute__((mode(V2SI)));
