// A lane's unit (#4687) compiled after made-a.c: __LINE__ pasted into a name and stringified.
#define MADE_STR_(x) #x
#define MADE_STR(x) MADE_STR_(x)
#define MADE_CAT_(a, b) a##b
#define MADE_CAT(a, b) MADE_CAT_(a, b)
int MADE_CAT(made_unique_, __LINE__) = 1;
const char* made_b_where = "made-b.c:" MADE_STR(__LINE__);
