int g __attribute__((mode(sizeof(struct Inline { int field; } *) + missing_gnu)));
_Static_assert(sizeof(struct Inline) == sizeof(int), "struct retained");
[[gnu::mode(_Alignof(union Prefix { long field; }) + missing_prefix)]] int p;
_Static_assert(sizeof(union Prefix) == sizeof(long), "union retained");
int s [[gnu::mode(sizeof(enum Suffix { suffix_value = 7 }) + missing_suffix)]];
_Static_assert(suffix_value == 7, "enumerator retained");
int a __attribute__((mode((sizeof(struct { struct { int field; } inner; }) + missing_anonymous))));
int __attribute__((unused, mode(1 + sizeof(struct Middle { int field; }) + sizeof(union Later { double value; }) + missing_middle))) middle;
_Static_assert(sizeof(struct Middle) == sizeof(int), "first definition retained");
_Static_assert(sizeof(union Later) == sizeof(double), "second definition retained");
int [[gnu::mode(sizeof(struct MidC23 { int field; }) + missing_mid_c23)]] mid_c23;
_Static_assert(sizeof(struct MidC23) == sizeof(int), "specifier definition retained");
[[gnu::mode(sizeof(struct Kept { int field; } *) + 2)]] int handle_mode;
_Static_assert(sizeof(struct Kept) == sizeof(int), "rejected argument retains tag");
[[unknown::mode(sizeof(struct Ignored { int field; }) + no_diag)]] int ignored;
struct Ignored { char control; };
_Static_assert(sizeof(struct Ignored) == 1, "ignored attribute introduces no definition");
void local(void) {
  int loc [[gnu::mode(sizeof(struct Local { int field; }) + missing_local)]];
  _Static_assert(sizeof(struct Local) == sizeof(int), "local tag retained");
}
struct Outer {
  int field __attribute__((mode(sizeof(struct Member { int member; }) + missing_member)));
};
_Static_assert(sizeof(struct Member) == sizeof(int), "member tag retained");
void param(int value __attribute__((mode(sizeof(struct Param { int member; }) + missing_param))));
struct Param { char unrelated; };
#define MODE(EX) __attribute__((mode(EX)))
int macro MODE(sizeof(struct Macro { int member; }[2]) + outside_macro);
_Static_assert(sizeof(struct Macro) == sizeof(int), "tag retained from macro");
int array MODE(sizeof(struct Array { char member; }[-2]) + outside_array);
_Static_assert(sizeof(struct Array) == 1, "tag retained after invalid array");
int q __attribute__((aligned(8), mode(sizeof(struct Q { int member; }) + missing_q)));
_Static_assert(sizeof(struct Q) == sizeof(int), "definition after a numeric attribute argument");
[[gnu::aligned(8), gnu::mode(sizeof(struct R { int member; }) + missing_r)]] int r;
_Static_assert(sizeof(struct R) == sizeof(int), "definition after a C23 numeric attribute argument");
