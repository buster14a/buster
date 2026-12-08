    {
        .name = "left",
        .source =
            "long f(long a, long b, long c) { return a + b << c; }\n"
        ,
        .said =
            "$R/unit.c:1:43: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b, long c) { return a + b << c; }\n"
            "      |                                         ~~^~~ ~~\n"
            "$R/unit.c:1:43: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b, long c) { return a + b << c; }\n"
            "      |                                           ^\n"
            "      |                                         (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "right",
        .source =
            "long f(long a, long b, long c) { return a << b + c; }\n"
        ,
        .said =
            "$R/unit.c:1:48: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b, long c) { return a << b + c; }\n"
            "      |                                           ~~ ~~^~~\n"
            "$R/unit.c:1:48: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b, long c) { return a << b + c; }\n"
            "      |                                                ^  \n"
            "      |                                              (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "both",
        .source =
            "long f(long a, long b, long c, long d) { return a - b >> c + d; }\n"
        ,
        .said =
            "$R/unit.c:1:51: warning: operator '>>' has lower precedence than '-'; '-' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b, long c, long d) { return a - b >> c + d; }\n"
            "      |                                                 ~~^~~ ~~\n"
            "$R/unit.c:1:51: note: place parentheses around the '-' expression to silence this warning\n"
            "    1 | long f(long a, long b, long c, long d) { return a - b >> c + d; }\n"
            "      |                                                   ^\n"
            "      |                                                 (    )\n"
            "$R/unit.c:1:60: warning: operator '>>' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b, long c, long d) { return a - b >> c + d; }\n"
            "      |                                                       ~~ ~~^~~\n"
            "$R/unit.c:1:60: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b, long c, long d) { return a - b >> c + d; }\n"
            "      |                                                            ^  \n"
            "      |                                                          (    )\n"
            "2 warnings generated.\n"
        ,
    },
    {
        .name = "bit-pattern",
        .source =
            "unsigned f(unsigned c, unsigned d, unsigned e) { return c - 0xd7c0 << 10 | d << e + 0377; }\n"
        ,
        .said =
            "$R/unit.c:1:59: warning: operator '<<' has lower precedence than '-'; '-' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | unsigned f(unsigned c, unsigned d, unsigned e) { return c - 0xd7c0 << 10 | d << e + 0377; }\n"
            "      |                                                         ~~^~~~~~~~ ~~\n"
            "$R/unit.c:1:59: note: place parentheses around the '-' expression to silence this warning\n"
            "    1 | unsigned f(unsigned c, unsigned d, unsigned e) { return c - 0xd7c0 << 10 | d << e + 0377; }\n"
            "      |                                                           ^\n"
            "      |                                                         (         )\n"
            "$R/unit.c:1:83: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | unsigned f(unsigned c, unsigned d, unsigned e) { return c - 0xd7c0 << 10 | d << e + 0377; }\n"
            "      |                                                                              ~~ ~~^~~~~~\n"
            "$R/unit.c:1:83: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | unsigned f(unsigned c, unsigned d, unsigned e) { return c - 0xd7c0 << 10 | d << e + 0377; }\n"
            "      |                                                                                   ^     \n"
            "      |                                                                                 (       )\n"
            "2 warnings generated.\n"
        ,
    },
    {
        .name = "nested",
        .source =
            "long f(long a, long b, long c, long x) { return x << (a + b << c); }\n"
        ,
        .said =
            "$R/unit.c:1:57: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b, long c, long x) { return x << (a + b << c); }\n"
            "      |                                                       ~~^~~ ~~\n"
            "$R/unit.c:1:57: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b, long c, long x) { return x << (a + b << c); }\n"
            "      |                                                         ^\n"
            "      |                                                       (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "inner first",
        .source =
            "long f(long a, long b, long c, long d, long e) { return a + b << (c - d >> e); }\n"
        ,
        .said =
            "$R/unit.c:1:69: warning: operator '>>' has lower precedence than '-'; '-' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b, long c, long d, long e) { return a + b << (c - d >> e); }\n"
            "      |                                                                   ~~^~~ ~~\n"
            "$R/unit.c:1:69: note: place parentheses around the '-' expression to silence this warning\n"
            "    1 | long f(long a, long b, long c, long d, long e) { return a + b << (c - d >> e); }\n"
            "      |                                                                     ^\n"
            "      |                                                                   (    )\n"
            "$R/unit.c:1:59: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b, long c, long d, long e) { return a + b << (c - d >> e); }\n"
            "      |                                                         ~~^~~ ~~\n"
            "$R/unit.c:1:59: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b, long c, long d, long e) { return a + b << (c - d >> e); }\n"
            "      |                                                           ^\n"
            "      |                                                         (    )\n"
            "2 warnings generated.\n"
        ,
    },
    {
        .name = "chain",
        .source =
            "long f(long a, long b, long c, long d) { return a << b + c << d; }\n"
        ,
        .said =
            "$R/unit.c:1:56: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b, long c, long d) { return a << b + c << d; }\n"
            "      |                                                   ~~ ~~^~~\n"
            "$R/unit.c:1:56: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b, long c, long d) { return a << b + c << d; }\n"
            "      |                                                        ^\n"
            "      |                                                      (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "two shifts",
        .source =
            "long f(long a, long b, long c) { return a << b >> c + 1; }\n"
        ,
        .said =
            "$R/unit.c:1:53: warning: operator '>>' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b, long c) { return a << b >> c + 1; }\n"
            "      |                                                ~~ ~~^~~\n"
            "$R/unit.c:1:53: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b, long c) { return a << b >> c + 1; }\n"
            "      |                                                     ^  \n"
            "      |                                                   (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "lower operators",
        .source =
            "long f(long a, long b) { return a + b << 2 | a - b >> 1; }\n"
        ,
        .said =
            "$R/unit.c:1:35: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b) { return a + b << 2 | a - b >> 1; }\n"
            "      |                                 ~~^~~ ~~\n"
            "$R/unit.c:1:35: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b) { return a + b << 2 | a - b >> 1; }\n"
            "      |                                   ^\n"
            "      |                                 (    )\n"
            "$R/unit.c:1:48: warning: operator '>>' has lower precedence than '-'; '-' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b) { return a + b << 2 | a - b >> 1; }\n"
            "      |                                              ~~^~~ ~~\n"
            "$R/unit.c:1:48: note: place parentheses around the '-' expression to silence this warning\n"
            "    1 | long f(long a, long b) { return a + b << 2 | a - b >> 1; }\n"
            "      |                                                ^\n"
            "      |                                              (    )\n"
            "2 warnings generated.\n"
        ,
    },
    {
        .name = "left chain",
        .source =
            "long f(long a, long b, long c) { return a - b - c << 1; }\n"
        ,
        .said =
            "$R/unit.c:1:47: warning: operator '<<' has lower precedence than '-'; '-' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b, long c) { return a - b - c << 1; }\n"
            "      |                                         ~~~~~~^~~ ~~\n"
            "$R/unit.c:1:47: note: place parentheses around the '-' expression to silence this warning\n"
            "    1 | long f(long a, long b, long c) { return a - b - c << 1; }\n"
            "      |                                               ^\n"
            "      |                                         (        )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "product",
        .source =
            "long f(long a, long b, long c) { return a * b + c << 2; }\n"
        ,
        .said =
            "$R/unit.c:1:47: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b, long c) { return a * b + c << 2; }\n"
            "      |                                         ~~~~~~^~~ ~~\n"
            "$R/unit.c:1:47: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b, long c) { return a * b + c << 2; }\n"
            "      |                                               ^\n"
            "      |                                         (        )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "cast",
        .source =
            "long f(int a, long b) { return (long)a + b << 2; }\n"
        ,
        .said =
            "$R/unit.c:1:40: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(int a, long b) { return (long)a + b << 2; }\n"
            "      |                                ~~~~~~~~^~~ ~~\n"
            "$R/unit.c:1:40: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(int a, long b) { return (long)a + b << 2; }\n"
            "      |                                        ^\n"
            "      |                                (          )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "typedef cast",
        .source =
            "typedef unsigned long T; long f(int a, long b) { return (T)a + b << 2; }\n"
        ,
        .said =
            "$R/unit.c:1:62: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | typedef unsigned long T; long f(int a, long b) { return (T)a + b << 2; }\n"
            "      |                                                         ~~~~~^~~ ~~\n"
            "$R/unit.c:1:62: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | typedef unsigned long T; long f(int a, long b) { return (T)a + b << 2; }\n"
            "      |                                                              ^\n"
            "      |                                                         (       )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "sizeof",
        .source =
            "long f(int a, long b) { return sizeof a + b << 2; }\n"
        ,
        .said =
            "$R/unit.c:1:41: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(int a, long b) { return sizeof a + b << 2; }\n"
            "      |                                ~~~~~~~~~^~~ ~~\n"
            "$R/unit.c:1:41: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(int a, long b) { return sizeof a + b << 2; }\n"
            "      |                                         ^\n"
            "      |                                (           )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "sizeof type",
        .source =
            "long f(int a, long b) { return sizeof(int) + b << 2; }\n"
        ,
        .said =
            "$R/unit.c:1:44: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(int a, long b) { return sizeof(int) + b << 2; }\n"
            "      |                                ~~~~~~~~~~~~^~~ ~~\n"
            "$R/unit.c:1:44: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(int a, long b) { return sizeof(int) + b << 2; }\n"
            "      |                                            ^\n"
            "      |                                (              )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "unary",
        .source =
            "long f(long a, long b, long c) { return -a + b << c; }\n"
        ,
        .said =
            "$R/unit.c:1:44: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b, long c) { return -a + b << c; }\n"
            "      |                                         ~~~^~~ ~~\n"
            "$R/unit.c:1:44: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b, long c) { return -a + b << c; }\n"
            "      |                                            ^\n"
            "      |                                         (     )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "unary right",
        .source =
            "long f(long a, long b, long c) { return a << -b + c; }\n"
        ,
        .said =
            "$R/unit.c:1:49: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b, long c) { return a << -b + c; }\n"
            "      |                                           ~~ ~~~^~~\n"
            "$R/unit.c:1:49: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b, long c) { return a << -b + c; }\n"
            "      |                                                 ^  \n"
            "      |                                              (     )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "dereference",
        .source =
            "long f(long* a, long b) { return *a + b << 2; }\n"
        ,
        .said =
            "$R/unit.c:1:37: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long* a, long b) { return *a + b << 2; }\n"
            "      |                                  ~~~^~~ ~~\n"
            "$R/unit.c:1:37: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long* a, long b) { return *a + b << 2; }\n"
            "      |                                     ^\n"
            "      |                                  (     )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "address",
        .source =
            "long g; long f(long b) { return (long)&g + b << 2; }\n"
        ,
        .said =
            "$R/unit.c:1:42: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long g; long f(long b) { return (long)&g + b << 2; }\n"
            "      |                                 ~~~~~~~~~^~~ ~~\n"
            "$R/unit.c:1:42: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long g; long f(long b) { return (long)&g + b << 2; }\n"
            "      |                                          ^\n"
            "      |                                 (           )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "increment",
        .source =
            "long f(long a, long b) { return a++ + b << 2; }\n"
        ,
        .said =
            "$R/unit.c:1:37: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b) { return a++ + b << 2; }\n"
            "      |                                 ~~~~^~~ ~~\n"
            "$R/unit.c:1:37: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b) { return a++ + b << 2; }\n"
            "      |                                     ^\n"
            "      |                                 (      )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "call",
        .source =
            "long g(long, long); long f(long a, long b, long c, long d) { return g(a + b << c, d); }\n"
        ,
        .said =
            "$R/unit.c:1:73: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long g(long, long); long f(long a, long b, long c, long d) { return g(a + b << c, d); }\n"
            "      |                                                                       ~~^~~ ~~\n"
            "$R/unit.c:1:73: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long g(long, long); long f(long a, long b, long c, long d) { return g(a + b << c, d); }\n"
            "      |                                                                         ^\n"
            "      |                                                                       (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "index",
        .source =
            "long f(long* v, long i) { return v[i + 1 << 2]; }\n"
        ,
        .said =
            "$R/unit.c:1:38: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long* v, long i) { return v[i + 1 << 2]; }\n"
            "      |                                    ~~^~~ ~~\n"
            "$R/unit.c:1:38: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long* v, long i) { return v[i + 1 << 2]; }\n"
            "      |                                      ^\n"
            "      |                                    (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "subscripts",
        .source =
            "long f(long (*m)[4], long i) { return m[i][1] + m[0][i] << 2; }\n"
        ,
        .said =
            "$R/unit.c:1:47: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long (*m)[4], long i) { return m[i][1] + m[0][i] << 2; }\n"
            "      |                                       ~~~~~~~~^~~~~~~~~ ~~\n"
            "$R/unit.c:1:47: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long (*m)[4], long i) { return m[i][1] + m[0][i] << 2; }\n"
            "      |                                               ^\n"
            "      |                                       (                )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "member",
        .source =
            "struct s { long a, b; }; long f(struct s* p) { return p->a + p->b << 3; }\n"
        ,
        .said =
            "$R/unit.c:1:60: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | struct s { long a, b; }; long f(struct s* p) { return p->a + p->b << 3; }\n"
            "      |                                                       ~~~~~^~~~~~ ~~\n"
            "$R/unit.c:1:60: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | struct s { long a, b; }; long f(struct s* p) { return p->a + p->b << 3; }\n"
            "      |                                                            ^\n"
            "      |                                                       (          )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "conditional",
        .source =
            "long f(long p, long a, long b, long c, long d) { return p ? a + b << c : d; }\n"
        ,
        .said =
            "$R/unit.c:1:63: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long p, long a, long b, long c, long d) { return p ? a + b << c : d; }\n"
            "      |                                                             ~~^~~ ~~\n"
            "$R/unit.c:1:63: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long p, long a, long b, long c, long d) { return p ? a + b << c : d; }\n"
            "      |                                                               ^\n"
            "      |                                                             (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "assignment",
        .source =
            "long f(long a, long b) { long x; x = a + b << 2; return x; }\n"
        ,
        .said =
            "$R/unit.c:1:40: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b) { long x; x = a + b << 2; return x; }\n"
            "      |                                      ~~^~~ ~~\n"
            "$R/unit.c:1:40: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b) { long x; x = a + b << 2; return x; }\n"
            "      |                                        ^\n"
            "      |                                      (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "condition",
        .source =
            "long f(long a, long b) { if (a + b << 2) return 1; return 0; }\n"
        ,
        .said =
            "$R/unit.c:1:32: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b) { if (a + b << 2) return 1; return 0; }\n"
            "      |                              ~~^~~ ~~\n"
            "$R/unit.c:1:32: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b) { if (a + b << 2) return 1; return 0; }\n"
            "      |                                ^\n"
            "      |                              (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "loop",
        .source =
            "long f(long a, long b) { while (a - b >> 2) { a -= 1; } return a; }\n"
        ,
        .said =
            "$R/unit.c:1:35: warning: operator '>>' has lower precedence than '-'; '-' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b) { while (a - b >> 2) { a -= 1; } return a; }\n"
            "      |                                 ~~^~~ ~~\n"
            "$R/unit.c:1:35: note: place parentheses around the '-' expression to silence this warning\n"
            "    1 | long f(long a, long b) { while (a - b >> 2) { a -= 1; } return a; }\n"
            "      |                                   ^\n"
            "      |                                 (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "do",
        .source =
            "long f(long a, long b) { do { a -= 1; } while (a - b >> 1); return a; }\n"
        ,
        .said =
            "$R/unit.c:1:50: warning: operator '>>' has lower precedence than '-'; '-' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b) { do { a -= 1; } while (a - b >> 1); return a; }\n"
            "      |                                                ~~^~~ ~~\n"
            "$R/unit.c:1:50: note: place parentheses around the '-' expression to silence this warning\n"
            "    1 | long f(long a, long b) { do { a -= 1; } while (a - b >> 1); return a; }\n"
            "      |                                                  ^\n"
            "      |                                                (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "switch",
        .source =
            "long f(long a, long b) { switch (a + b << 1) { case 2: return 1; default: return 0; } }\n"
        ,
        .said =
            "$R/unit.c:1:36: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b) { switch (a + b << 1) { case 2: return 1; default: return 0; } }\n"
            "      |                                  ~~^~~ ~~\n"
            "$R/unit.c:1:36: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b) { switch (a + b << 1) { case 2: return 1; default: return 0; } }\n"
            "      |                                    ^\n"
            "      |                                  (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "for",
        .source =
            "long f(long a, long b) { long s = 0; for (long i = a + b << 1; i > 0; i -= 1) { s += i; } return s; }\n"
        ,
        .said =
            "$R/unit.c:1:54: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b) { long s = 0; for (long i = a + b << 1; i > 0; i -= 1) { s += i; } return s; }\n"
            "      |                                                    ~~^~~ ~~\n"
            "$R/unit.c:1:54: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b) { long s = 0; for (long i = a + b << 1; i > 0; i -= 1) { s += i; } return s; }\n"
            "      |                                                      ^\n"
            "      |                                                    (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "initializers",
        .source =
            "long f(long a, long b) { long x = a + b << 2, y = a << b - 1; return x + y; }\n"
        ,
        .said =
            "$R/unit.c:1:37: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b) { long x = a + b << 2, y = a << b - 1; return x + y; }\n"
            "      |                                   ~~^~~ ~~\n"
            "$R/unit.c:1:37: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b) { long x = a + b << 2, y = a << b - 1; return x + y; }\n"
            "      |                                     ^\n"
            "      |                                   (    )\n"
            "$R/unit.c:1:58: warning: operator '<<' has lower precedence than '-'; '-' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b) { long x = a + b << 2, y = a << b - 1; return x + y; }\n"
            "      |                                                     ~~ ~~^~~\n"
            "$R/unit.c:1:58: note: place parentheses around the '-' expression to silence this warning\n"
            "    1 | long f(long a, long b) { long x = a + b << 2, y = a << b - 1; return x + y; }\n"
            "      |                                                          ^  \n"
            "      |                                                        (    )\n"
            "2 warnings generated.\n"
        ,
    },
    {
        .name = "two statements",
        .source =
            "long f(long a, long b) { long x = a + b << 2; long y = a - b >> 1; return x | y; }\n"
        ,
        .said =
            "$R/unit.c:1:37: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b) { long x = a + b << 2; long y = a - b >> 1; return x | y; }\n"
            "      |                                   ~~^~~ ~~\n"
            "$R/unit.c:1:37: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b) { long x = a + b << 2; long y = a - b >> 1; return x | y; }\n"
            "      |                                     ^\n"
            "      |                                   (    )\n"
            "$R/unit.c:1:58: warning: operator '>>' has lower precedence than '-'; '-' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b) { long x = a + b << 2; long y = a - b >> 1; return x | y; }\n"
            "      |                                                        ~~^~~ ~~\n"
            "$R/unit.c:1:58: note: place parentheses around the '-' expression to silence this warning\n"
            "    1 | long f(long a, long b) { long x = a + b << 2; long y = a - b >> 1; return x | y; }\n"
            "      |                                                          ^\n"
            "      |                                                        (    )\n"
            "2 warnings generated.\n"
        ,
    },
    {
        .name = "tabs",
        .source =
            "long f(long a, long b)\n"
            "{\n"
            "\treturn\ta\t+ b\t<< 2;\n"
            "}\n"
        ,
        .said =
            "$R/unit.c:3:11: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    3 |         return  a       + b     << 2;\n"
            "      |                 ~~~~~~~~^~~     ~~\n"
            "$R/unit.c:3:11: note: place parentheses around the '+' expression to silence this warning\n"
            "    3 |         return  a       + b     << 2;\n"
            "      |                         ^\n"
            "      |                 (          )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "string",
        .source =
            "long f(long b) { return sizeof(\"ab\") + b << 2; }\n"
        ,
        .said =
            "$R/unit.c:1:38: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long b) { return sizeof(\"ab\") + b << 2; }\n"
            "      |                         ~~~~~~~~~~~~~^~~ ~~\n"
            "$R/unit.c:1:38: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long b) { return sizeof(\"ab\") + b << 2; }\n"
            "      |                                      ^\n"
            "      |                         (               )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "character",
        .source =
            "long f(long b) { return 'a' + b << 2; }\n"
        ,
        .said =
            "$R/unit.c:1:29: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long b) { return 'a' + b << 2; }\n"
            "      |                         ~~~~^~~ ~~\n"
            "$R/unit.c:1:29: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long b) { return 'a' + b << 2; }\n"
            "      |                             ^\n"
            "      |                         (      )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "hexadecimal",
        .source =
            "long f(long b) { return b << 0x10 + 1; }\n"
        ,
        .said =
            "$R/unit.c:1:35: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long b) { return b << 0x10 + 1; }\n"
            "      |                           ~~ ~~~~~^~~\n"
            "$R/unit.c:1:35: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long b) { return b << 0x10 + 1; }\n"
            "      |                                   ^  \n"
            "      |                              (       )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "line 10000",
        .blank_lines = 9999,
        .source =
            "long f(long a, long b) { return a + b << 2; }\n"
        ,
        .said =
            "$R/unit.c:10000:35: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            " 10000 | long f(long a, long b) { return a + b << 2; }\n"
            "       |                                 ~~^~~ ~~\n"
            "$R/unit.c:10000:35: note: place parentheses around the '+' expression to silence this warning\n"
            " 10000 | long f(long a, long b) { return a + b << 2; }\n"
            "       |                                   ^\n"
            "       |                                 (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "cast then negation",
        .source =
            "typedef long T; long f(long a, long b, long c) { return (T)-a << 2 | b + c << 1; }\n"
        ,
        .said =
            "$R/unit.c:1:72: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | typedef long T; long f(long a, long b, long c) { return (T)-a << 2 | b + c << 1; }\n"
            "      |                                                                      ~~^~~ ~~\n"
            "$R/unit.c:1:72: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | typedef long T; long f(long a, long b, long c) { return (T)-a << 2 | b + c << 1; }\n"
            "      |                                                                        ^\n"
            "      |                                                                      (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "shadowed typedef",
        .source =
            "typedef long T; long f(long a, long b) { long T = a; return (T) + b << 2; }\n"
        ,
        .said =
            "$R/unit.c:1:65: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | typedef long T; long f(long a, long b) { long T = a; return (T) + b << 2; }\n"
            "      |                                                             ~~~~^~~ ~~\n"
            "$R/unit.c:1:65: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | typedef long T; long f(long a, long b) { long T = a; return (T) + b << 2; }\n"
            "      |                                                                 ^\n"
            "      |                                                             (      )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "unevaluated",
        .source =
            "long f(long a, long b) { return sizeof(a + b << 1); }\n"
        ,
        .said =
            "$R/unit.c:1:42: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b) { return sizeof(a + b << 1); }\n"
            "      |                                        ~~^~~ ~~\n"
            "$R/unit.c:1:42: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b) { return sizeof(a + b << 1); }\n"
            "      |                                          ^\n"
            "      |                                        (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "dead branch",
        .source =
            "long f(long a, long b) { return 0 ? a + b << 1 : 2; }\n"
        ,
        .said =
            "$R/unit.c:1:39: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a, long b) { return 0 ? a + b << 1 : 2; }\n"
            "      |                                     ~~^~~ ~~\n"
            "$R/unit.c:1:39: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a, long b) { return 0 ? a + b << 1 : 2; }\n"
            "      |                                       ^\n"
            "      |                                     (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "calls",
        .source =
            "long g(long); long f(long* v, long a) { return g(v[a])+v[0] << 1; }\n"
        ,
        .said =
            "$R/unit.c:1:55: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long g(long); long f(long* v, long a) { return g(v[a])+v[0] << 1; }\n"
            "      |                                                ~~~~~~~^~~~~ ~~\n"
            "$R/unit.c:1:55: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long g(long); long f(long* v, long a) { return g(v[a])+v[0] << 1; }\n"
            "      |                                                       ^\n"
            "      |                                                (           )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "pointers",
        .source =
            "long f(char* p, char* q) { return p - q >> 1; }\n"
        ,
        .said =
            "$R/unit.c:1:37: warning: operator '>>' has lower precedence than '-'; '-' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(char* p, char* q) { return p - q >> 1; }\n"
            "      |                                   ~~^~~ ~~\n"
            "$R/unit.c:1:37: note: place parentheses around the '-' expression to silence this warning\n"
            "    1 | long f(char* p, char* q) { return p - q >> 1; }\n"
            "      |                                     ^\n"
            "      |                                   (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "label address",
        .source =
            "long f(long a) { l: return (long)&&l + a << 1; }\n"
        ,
        .said =
            "$R/unit.c:1:38: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | long f(long a) { l: return (long)&&l + a << 1; }\n"
            "      |                            ~~~~~~~~~~^~~ ~~\n"
            "$R/unit.c:1:38: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | long f(long a) { l: return (long)&&l + a << 1; }\n"
            "      |                                      ^\n"
            "      |                            (            )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "static function",
        .source =
            "static inline long f(long a, long b) { return a + b << 1; } long g(long a) { return f(a, 1); }\n"
        ,
        .said =
            "$R/unit.c:1:49: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    1 | static inline long f(long a, long b) { return a + b << 1; } long g(long a) { return f(a, 1); }\n"
            "      |                                               ~~^~~ ~~\n"
            "$R/unit.c:1:49: note: place parentheses around the '+' expression to silence this warning\n"
            "    1 | static inline long f(long a, long b) { return a + b << 1; } long g(long a) { return f(a, 1); }\n"
            "      |                                                 ^\n"
            "      |                                               (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "header",
        .source =
            "#include \"beside.h\"\n"
            "long f(long a) { return beside(a); }\n"
        ,
        .said =
            "In file included from $R/unit.c:1:\n"
            "$R/beside.h:3:10: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    3 |         return x+1UL<<3;\n"
            "      |                ~^~~~~~\n"
            "$R/beside.h:3:10: note: place parentheses around the '+' expression to silence this warning\n"
            "    3 |         return x+1UL<<3;\n"
            "      |                 ^   \n"
            "      |                (    )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "include stack",
        .source =
            "#include \"sub/one.h\"\n"
            "long h(long x) { return found(x) - 2 >> 1; }\n"
            "#include \"beside.h\"\n"
            "long k(long x) { return beside(x); }\n"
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
            "$R/unit.c:2:34: warning: operator '>>' has lower precedence than '-'; '-' will be evaluated first [-Wshift-op-parentheses]\n"
            "    2 | long h(long x) { return found(x) - 2 >> 1; }\n"
            "      |                         ~~~~~~~~~^~~ ~~\n"
            "$R/unit.c:2:34: note: place parentheses around the '-' expression to silence this warning\n"
            "    2 | long h(long x) { return found(x) - 2 >> 1; }\n"
            "      |                                  ^\n"
            "      |                         (           )\n"
            "In file included from $R/unit.c:3:\n"
            "$R/beside.h:3:10: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    3 |         return x+1UL<<3;\n"
            "      |                ~^~~~~~\n"
            "$R/beside.h:3:10: note: place parentheses around the '+' expression to silence this warning\n"
            "    3 |         return x+1UL<<3;\n"
            "      |                 ^   \n"
            "      |                (    )\n"
            "3 warnings generated.\n"
        ,
    },
    {
        .name = "system header",
        .source =
            "#include <quiet.h>\n"
            "long f(long a) { return quiet(a); }\n"
        ,
        .said =
            ""
        ,
    },
    {
        .name = "system header and its own",
        .source =
            "#include <quiet.h>\n"
            "long f(long a, long b) { return quiet(a) + b << 1; }\n"
        ,
        .said =
            "$R/unit.c:2:42: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
            "    2 | long f(long a, long b) { return quiet(a) + b << 1; }\n"
            "      |                                 ~~~~~~~~~^~~ ~~\n"
            "$R/unit.c:2:42: note: place parentheses around the '+' expression to silence this warning\n"
            "    2 | long f(long a, long b) { return quiet(a) + b << 1; }\n"
            "      |                                          ^\n"
            "      |                                 (           )\n"
            "1 warning generated.\n"
        ,
    },
    {
        .name = "statement expression",
        .source =
            "long f(long a, long b) { return ({ long x = a + b << 1; x; }); }\n"
        ,
        .leaves = "a full expression it doesn't read",
    },
    {
        .name = "macro",
        .source =
            "#define SH(a, b) a + b << 2\n"
            "long f(long a, long b) { return SH(a, b); }\n"
        ,
        .leaves = "a token not written where it lies, or not on the caret's line",
    },
    {
        .name = "macro argument",
        .source =
            "#define ID(x) x\n"
            "long f(long a, long b) { return ID(a) + b << 2; }\n"
        ,
        .leaves = "a token not written where it lies, or not on the caret's line",
    },
    {
        .name = "two lines",
        .source =
            "long f(long a, long b)\n"
            "{\n"
            "    return a +\n"
            "        b << 2;\n"
            "}\n"
        ,
        .leaves = "a token not written where it lies, or not on the caret's line",
    },
    {
        .name = "brace list",
        .source =
            "long f(long a, long b) { long v[2] = { a + b << 1, 0 }; return v[0]; }\n"
        ,
        .leaves = "a full expression it doesn't read",
    },
    {
        .name = "for step",
        .source =
            "long f(long a, long b) { long s = 0; for (long i = 0; i < a; i = i + b << 1) { s += i; } return s; }\n"
        ,
        .leaves = "outside a full expression of the window",
    },
    {
        .name = "#line",
        .source =
            "#line 100\n"
            "long f(long a, long b) { return a + b << 1; }\n"
        ,
        .leaves = "a token not written where it lies, or not on the caret's line",
    },
    {
        .name = "diagnostic pragma",
        .source =
            "#pragma GCC diagnostic push\n"
            "long f(long a, long b) { return a + b << 1; }\n"
            "#pragma GCC diagnostic pop\n"
        ,
        .leaves = "a token not written where it lies, or not on the caret's line",
    },
    {
        .name = "byte past ASCII",
        .source =
            "long f(long a, long b) { return a + b << 1; /* caf\xc3" "\xa9" " */ }\n"
        ,
        .leaves = "a line that is not plain text",
    },
