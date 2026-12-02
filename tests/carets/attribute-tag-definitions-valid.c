char a __attribute__((aligned(sizeof(struct A { int member[4]; }))));
[[gnu::aligned(sizeof(struct B { int member[4]; }))]] char b;
_Static_assert(sizeof(struct A) == 16, "tag complete");
_Static_assert(sizeof(struct B) == 16, "tag complete");
_Static_assert(__alignof__(a) == 16, "GNU alignment uses the definition");
_Static_assert(__alignof__(b) == 16, "C23 alignment uses the definition");
