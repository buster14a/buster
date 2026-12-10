    {
        .name = "two-of-three",
        .source =
            "int f(int a, int b, int c) { return b; }\n"
        ,
        .said =
            "$R/unit.c:1:11: warning: unused parameter 'a' [-Wunused-parameter]\n"
            "    1 | int f(int a, int b, int c) { return b; }\n"
            "      |           ^\n"
            "$R/unit.c:1:25: warning: unused parameter 'c' [-Wunused-parameter]\n"
            "    1 | int f(int a, int b, int c) { return b; }\n"
            "      |                         ^\n"
            "2 warnings generated.\n"
        ,
    },
    {
        .name = "in-order",
        .source =
            "int g(int first, int second,\n"
            "      int third)\n"
            "{\n"
            "\treturn 0;\n"
            "}\n"
        ,
        .said =
            "$R/unit.c:1:11: warning: unused parameter 'first' [-Wunused-parameter]\n"
            "    1 | int g(int first, int second,\n"
            "      |           ^\n"
            "$R/unit.c:1:22: warning: unused parameter 'second' [-Wunused-parameter]\n"
            "    1 | int g(int first, int second,\n"
            "      |                      ^\n"
            "$R/unit.c:2:11: warning: unused parameter 'third' [-Wunused-parameter]\n"
            "    2 |       int third)\n"
            "      |           ^\n"
            "3 warnings generated.\n"
        ,
    },
    {
        .name = "functions",
        .source =
            "int f(int x) { return 0; }\n"
            "int g(int y) { return y; }\n"
            "int h(int z) { return 1; }\n"
        ,
        .said =
            "$R/unit.c:1:11: warning: unused parameter 'x' [-Wunused-parameter]\n"
            "    1 | int f(int x) { return 0; }\n"
            "      |           ^\n"
            "$R/unit.c:3:11: warning: unused parameter 'z' [-Wunused-parameter]\n"
            "    3 | int h(int z) { return 1; }\n"
            "      |           ^\n"
            "2 warnings generated.\n"
        ,
    },
    {
        .name = "shift-then-parameter",
        .source =
            "long g(long x, long unused) { return x+1<<2; }\n"
        ,
        .said =
            "$R/unit.c:1:39: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long g(long x, long unused) { return x+1<<2; }\n"
            "      |                                      ~^~~~\n"
            "$R/unit.c:1:39: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long g(long x, long unused) { return x+1<<2; }\n"
            "      |                                       ^ \n"
            "      |                                      (  )\n"
            "$R/unit.c:1:21: warning: unused parameter 'unused' [-Wunused-parameter]\n"
            "    1 | long g(long x, long unused) { return x+1<<2; }\n"
            "      |                     ^\n"
            "2 warnings generated.\n"
        ,
    },
    {
        .name = "parameter-then-shift",
        .source =
            "int f(int quiet) { return 0; }\n"
            "long g(long x) { return x - 1 >> 2; }\n"
        ,
        .said =
            "$R/unit.c:1:11: warning: unused parameter 'quiet' [-Wunused-parameter]\n"
            "    1 | int f(int quiet) { return 0; }\n"
            "      |           ^\n"
            "$R/unit.c:2:27: warning: operator '>>' has lower precedence than '-'; '-' will be evaluated first [-Wshift-op-parentheses]\n"
            "    2 | long g(long x) { return x - 1 >> 2; }\n"
            "      |                         ~~^~~ ~~\n"
            "$R/unit.c:2:27: note: place parentheses around the '-' expression to silence this warning\n"
            "    2 | long g(long x) { return x - 1 >> 2; }\n"
            "      |                           ^\n"
            "      |                         (    )\n"
            "2 warnings generated.\n"
        ,
    },
    {
        .name = "pointer-to-function",
        .source =
            "int k(int (*fp)(int), int z) { return z; }\n"
        ,
        .said =
            "$R/unit.c:1:13: warning: unused parameter 'fp' [-Wunused-parameter]\n"
            "    1 | int k(int (*fp)(int), int z) { return z; }\n"
            "      |             ^\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "array",
        .source =
            "int k(int a[], int n, const char *names[16]) { return n; }\n"
        ,
        .said =
            "$R/unit.c:1:11: warning: unused parameter 'a' [-Wunused-parameter]\n"
            "    1 | int k(int a[], int n, const char *names[16]) { return n; }\n"
            "      |           ^\n"
            "$R/unit.c:1:35: warning: unused parameter 'names' [-Wunused-parameter]\n"
            "    1 | int k(int a[], int n, const char *names[16]) { return n; }\n"
            "      |                                   ^\n"
            "2 warnings generated.\n"
        ,
    },
    {
        .name = "attribute",
        .source =
            "int f(int __attribute__((unused)) quiet, int said) { return 0; }\n"
        ,
        .said =
            "$R/unit.c:1:46: warning: unused parameter 'said' [-Wunused-parameter]\n"
            "    1 | int f(int __attribute__((unused)) quiet, int said) { return 0; }\n"
            "      |                                              ^\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "later-use",
        .source =
            "int n(int s, int arr[s], int t) { return arr[0]; }\n"
        ,
        .said =
            "$R/unit.c:1:30: warning: unused parameter 't' [-Wunused-parameter]\n"
            "    1 | int n(int s, int arr[s], int t) { return arr[0]; }\n"
            "      |                              ^\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "tabs",
        .source =
            "\tint\tf(int\ta,\tint b)\t{ return b; }\n"
        ,
        .said =
            "$R/unit.c:1:12: warning: unused parameter 'a' [-Wunused-parameter]\n"
            "    1 |         int     f(int   a,      int b)  { return b; }\n"
            "      |                         ^\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "long-line-number",
        .source =
            "int f(int a, int b) { return b; }\n"
        ,
        .blank_lines = 12345,
        .said =
            "$R/unit.c:12346:11: warning: unused parameter 'a' [-Wunused-parameter]\n"
            " 12346 | int f(int a, int b) { return b; }\n"
            "       |           ^\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "header",
        .source =
            "#include <stub.h>\n"
            "int f(int x) { return stub(x, 0); }\n"
        ,
        .said =
            "In file included from $R/unit.c:1:\n"
            "$R/inc/stub.h:1:36: warning: unused parameter 'flags' [-Wunused-parameter]\n"
            "    1 | static inline int stub(int fd, int flags)\n"
            "      |                                    ^\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "include-stack",
        .source =
            "#include \"sub/one.h\"\n"
            "int f(int x, int y) { return (int)found(x); }\n"
        ,
        .said =
            "In file included from $R/unit.c:1:\n"
            "In file included from $R/sub/one.h:1:\n"
            "In file included from $R/sub/two.h:1:\n"
            "$R/inc/found.h:1:45: warning: operator '>>' has lower precedence than '-'; '-' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | static inline long found(long x) { return x - 1 >> 2; }\n"
            "      |                                           ~~^~~ ~~\n"
            "$R/inc/found.h:1:45: note: place parentheses around the '-' expression to silence this warning\n"
            "    1 | static inline long found(long x) { return x - 1 >> 2; }\n"
            "      |                                             ^\n"
            "      |                                           (    )\n"
            "$R/unit.c:2:18: warning: unused parameter 'y' [-Wunused-parameter]\n"
            "    2 | int f(int x, int y) { return (int)found(x); }\n"
            "      |                  ^\n"
            "2 warnings generated.\n"
        ,
    },
    {
        .name = "system-header",
        .source =
            "#include <stubs.h>\n"
            "int f(int x) { return sys_stub(x, 0) + 0 * x; }\n"
            "int g(int y) { return 0; }\n"
        ,
        .said =
            "$R/unit.c:3:11: warning: unused parameter 'y' [-Wunused-parameter]\n"
            "    3 | int g(int y) { return 0; }\n"
            "      |           ^\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "static-inline",
        .source =
            "static inline int s(int a, int b) { return a; }\n"
            "int f(void) { return s(1, 2); }\n"
        ,
        .said =
            "$R/unit.c:1:32: warning: unused parameter 'b' [-Wunused-parameter]\n"
            "    1 | static inline int s(int a, int b) { return a; }\n"
            "      |                                ^\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "macro-name",
        .source =
            "#define P(n) int n\n"
            "int m(P(mm)) { return 0; }\n"
        ,
        .leaves = "an unused parameter whose name it can't place",
    },
    {
        .name = "macro-list",
        .source =
            "#define PARAMS (int a, int b)\n"
            "int m PARAMS { return a; }\n"
        ,
        .leaves = "an unused parameter whose name it can't place",
    },
    {
        .name = "empty-unit",
        .source =
            ""
        ,
        .said =
            "$R/unit.c:1:1: warning: ISO C requires a translation unit to contain at least one declaration [-Wempty-translation-unit]\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "empty-line",
        .source =
            "\n"
        ,
        .said =
            "$R/unit.c:1:1: warning: ISO C requires a translation unit to contain at least one declaration [-Wempty-translation-unit]\n"
            "    1 | \n"
            "      | ^\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "empty-directives",
        .source =
            "#define EMPTY 1\n"
            "#if EMPTY\n"
            "#endif\n"
            "\t\n"
        ,
        .said =
            "$R/unit.c:4:2: warning: ISO C requires a translation unit to contain at least one declaration [-Wempty-translation-unit]\n"
            "    4 |         \n"
            "      |         ^\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "empty-unterminated",
        .source =
            "#define EMPTY 1"
        ,
        .said =
            "$R/unit.c:1:16: warning: ISO C requires a translation unit to contain at least one declaration [-Wempty-translation-unit]\n"
            "    1 | #define EMPTY 1\n"
            "      |                ^\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "unused-static-system-header",
        .source =
            "#include <unused_sys.h>\n"
            "int f(void) { return 0; }\n"
        ,
        .said =
            ""
        ,
    },
    {
        .name = "unused-static-user-header",
        .source =
            "#include <unused_user.h>\n"
            "int f(void) { return 0; }\n"
        ,
        .leaves_plain = "a function or an object with internal linkage nothing names (-Wunused-function, -Wunused-variable, -Wunused-const-variable)",
    },
