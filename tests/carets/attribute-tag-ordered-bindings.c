extern char before;
void check_gnu(void) {
  char field __attribute__((aligned(sizeof(before) + sizeof(enum E { before = 4 }) - 1)));
  _Static_assert(__alignof__(field) == 4, "earlier ordinary binding retained");
  _Static_assert(before == 4, "later enumerator visible");
}
_Static_assert(sizeof(before) == 1, "outer scope restored");

typedef short Earlier;
void check_typedef(void) {
  char field [[gnu::aligned(sizeof(const Earlier) + sizeof(enum F { Earlier = 7 }) - 2)]];
  _Static_assert(__alignof__(field) == 4, "earlier typedef retained");
}

#define QUERY(name) sizeof(((name)))
extern short wrapped;
void check_macro(void) {
  [[gnu::aligned(QUERY(wrapped) + sizeof(enum G { wrapped = 5 }) - 2)]] char field;
  _Static_assert(__alignof__(field) == 4, "macro query retains its earlier binding");
  _Static_assert(wrapped == 5, "later enumerator visible");
}

enum Outside { remembered = 3 };
void check_enum(void) {
  [[gnu::aligned(remembered + sizeof(enum H { remembered = 9 }) - 3)]] char field;
  _Static_assert(__alignof__(field) == 4, "earlier enumerator value retained");
  _Static_assert(remembered == 9, "later enumerator visible");
}

extern short first;
void check_items(void) {
  char item __attribute__((aligned(sizeof(first)), aligned(sizeof(enum I { first = 11 }))));
  _Static_assert(__alignof__(item) == 4, "earlier item retains ordinary binding");
  _Static_assert(first == 11, "second item defines an enumerator");
}

extern char present;
char unshadowed __attribute__((aligned(sizeof(present) + sizeof(struct Complete { int member; }) - 1)));
_Static_assert(__alignof__(unshadowed) == 4, "ordinary query with record completion");

char number __attribute__((aligned(sizeof(enum J { left = 1 }) + left + sizeof(enum K { right = 2 }) - 1)));
_Static_assert(__alignof__(number) == 8, "ordered prefix resumes after two tags");
_Static_assert(left + right == 3, "both enumerators are visible");

#ifndef BUSTER_TEST_VALID_TAG_BINDINGS
extern char earlier;
void reject_gnu(void) {
  int value __attribute__((mode(sizeof(earlier) + sizeof(enum L { earlier = 7 }) + missing_gnu)));
  _Static_assert(earlier == 7, "enumerator survives failed attribute expression");
  int next = missing_later;
}
void reject_c23(void) {
  [[gnu::mode(sizeof(earlier) + sizeof(enum M { earlier = 8 }) + missing_c23)]] int value;
  _Static_assert(earlier == 8, "enumerator survives failed attribute expression");
}
[[unknown::aligned(sizeof(missing) + sizeof(enum Ignored { missing = 2 }))]] int dropped;
int missing = 2;
#endif
