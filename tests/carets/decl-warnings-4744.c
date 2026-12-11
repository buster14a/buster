/* #4744's declaration warnings, each section clang's: a message-less _Static_assert and a declaration after a label
   or at a compound's end are C23 extensions (-Wc23-extensions, before C23), a qualifier on a function type is
   -Wignored-qualifiers, and packed off a record or a member is -Wignored-attributes' "'packed' attribute ignored". */
#if defined(SECTION_STATIC_ASSERTS)
_Static_assert(1);
_Static_assert(1, "ok");
struct Asserted
{
    _Static_assert(1);
    int a;
};
static void asserted(void)
{
    _Static_assert(1);
}
#elif defined(SECTION_STATIC_ASSERT_FAIL)
_Static_assert(0);
_Static_assert(0, "no");
#elif defined(SECTION_QUALIFIERS)
typedef int F(void);
typedef const F G;
const F f;
volatile F v;
typedef const volatile F GV;
typedef const const F GD;
const F *p;
F const fc;
typedef const F *PF;
void takes(const F q);
const int ci = 1;
typedef const int CI;
const int *icp;
struct SF
{
    const F m;
};
#elif defined(SECTION_PACKED)
int __attribute__((packed)) a;
__attribute__((packed)) int b;
int c __attribute__((packed));
extern int __attribute__((packed)) d;
static int __attribute__((packed)) e;
typedef int __attribute__((packed)) T1;
typedef __attribute__((packed)) int T2;
__attribute__((packed)) typedef int T3;
int __attribute__((packed)) arr[3];
int __attribute__((packed)) multi1, multi2;
int single __attribute__((packed)), plain;
void param(int __attribute__((packed)) p);
void fpacked(void) __attribute__((packed));
void local(void)
{
    int __attribute__((packed)) x = 1;
    (void)x;
}
struct __attribute__((packed)) Packed
{
    char c;
    int i;
};
struct Packed packed_var;
struct MemberPacked
{
    int m __attribute__((packed));
};
enum __attribute__((packed)) PackedEnum
{
    PackedEnum0
};
struct Packed after_ref __attribute__((packed));
typedef struct
{
    char c;
    int i;
} __attribute__((packed)) PackedAnon;
#elif defined(SECTION_LABELS)
int after_case(int x)
{
    switch (x)
    {
    case 1:
        int a = x;
        return a;
    default:
        int b = 0;
        return b;
    }
}
int after_label(void)
{
    goto done;
done:
    int c = 1;
    return c;
}
int after_label_attr(void)
{
    goto done;
done: __attribute__((unused)) int d = 1;
    return d;
}
int after_typedef(void)
{
    goto done;
done:
    typedef int T;
    return 0;
}
int stacked(void)
{
    goto second;
first: second: int g = 1;
    return g;
}
int after_label_assert(void)
{
    goto done;
done: _Static_assert(1);
    return 0;
}
int after_label_c23attr(void)
{
    goto done;
done: [[maybe_unused]] int e = 1;
    return e;
}
int before_close(void)
{
    goto done;
done:
}
#elif defined(SECTION_LABEL_ERROR)
int after_case_error(int x)
{
    switch (x)
    {
    case 1: int a = undeclared;
        return a;
    }
    return 0;
}
#endif
