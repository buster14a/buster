    {
        .name = "defined(NAME) and defined NAME beside a macro of nothing, and an #else after a comment: the path's (#4688, #4691)",
        .argument = 5,
        .expected = 16,
        .source = "#define E\n#define A\n#if defined(A) E && defined A E\nlong a = 10;\n#else\nlong a = 20;\n#endif\nlong run(long x)\n{\n    long r = 1;\n#if 0\n    r = 3;\n#else/* after */\n    r = 1;\n#endif\n    return a + r + x;\n}\n",
    },
    {
        .name = "__builtin_isfpclass of a float and a double of every class, with integer constant expression masks (#4253)",
        .argument = 5,
        .expected = INT64_C(6865915986198466417),
        .source_path = "tests/tape/isfpclass/classify.c",
        .loud = true,
    },
    {
        .name = "a valid unreferenced static nodebug function of the user's own, compiled at its definition (#4718)",
        .argument = 5,
        .expected = 46,
        .source = "static int __attribute__((__nodebug__)) four(int x) { return x * 4; }\n"
                  "static int __attribute__((__nodebug__)) six(int x) { return x + 1; }\n"
                  "long run(long x) { return four((int)x) + 26; }\n",
    },
    {
        .name = "a wide literal whose prefix ends a front segment: the literal is the stopped call's (#4677)",
        .argument = 5,
        .expected = 103,
        .source_path = "tests/tape/literal-prefix/segment-end.c",
    },
    {
        .name = "CR LF line ends with a line comment, a directive and __LINE__: no lone carriage return, the path's (#4689)",
        .argument = 5,
        .expected = 610,
        .source = "long run(long x)\r\n{\r\n    long r = x; // a comment\r\n#define TWO 2\r\n    r = r * TWO;\r\n    return r + __LINE__ * 100;\r\n}\r\n",
    },
    {
        .name = "__PRETTY_FUNCTION__ of a definition without a prototype after a declaration with one: clang's `()` (#4601)",
        .argument = 5,
        .expected = 15,
        .source = "static long f3(void);\nstatic long f3()\n{\n    return (long)sizeof __PRETTY_FUNCTION__;\n}\nlong run(long x)\n{\n    return f3() + x;\n}\n",
    },
    {
        .name = "musttail returns made jumps, 200,000 deep in a bounded stack (#4245)",
        .argument = 10,
        .expected = 262398252933,
        .source_path = "tests/tape/musttail/deep.c",
    },
    {
        .name = "[[clang::musttail]] returns made jumps, after a label and as an if's body (#4245)",
        .argument = 10,
        .expected = 1200070,
        .source = "static long down(long n, long acc) { if (n == 0) return acc; [[clang::musttail]] return down(n - 1, acc + 1); }\n"
                  "static long via_label(long n, long acc) { if (n == 0) return acc; step: [[clang::musttail]] return via_label(n - 1, acc + 2); }\n"
                  "static long via_if(long n, long acc) { if (n == 0) return acc; if (n > 0) [[clang::musttail]] return via_if(n - 1, acc + 3); return acc; }\n"
                  "long run(long x) { return down(200000, x) + via_label(100000, x) * 2 + via_if(50000, x) * 4; }\n",
    },
    {
        .name = "musttail returns through an indexed table, 200,000 deep with side-effecting index and arguments (#4245)",
        .argument = 10,
        .expected = INT64_C(200210410028),
        .source_path = "tests/tape/musttail/indexed.c",
    },
    {
        .name = "musttail returns through an indexed table, [[clang::musttail]] and an index an argument reads (#4245)",
        .argument = 10,
        .expected = 2610688,
        .source = "static char* top;\n"
                  "static long near(void) { char here; long d = top - &here; return d < 8192 && d > -8192; }\n"
                  "typedef long step_fn(long n, long acc);\n"
                  "static long step_a(long n, long acc);\n"
                  "static long step_b(long n, long acc);\n"
                  "static step_fn* steps[2] = { step_a, step_b };\n"
                  "static long step_a(long n, long acc) { if (n == 0) return near() ? acc : -1; __attribute__((musttail)) return steps[n & 1](n - 1, acc + 1); }\n"
                  "static long step_b(long n, long acc) { if (n == 0) return near() ? acc : -1; [[clang::musttail]] return steps[n & 1](n - 1, acc + 3); }\n"
                  "typedef long order_fn(long n, long acc);\n"
                  "static long order_a(long n, long acc);\n"
                  "static long order_b(long n, long acc);\n"
                  "static order_fn* orders[2] = { order_a, order_b };\n"
                  "static long pick;\n"
                  "static long choice;\n"
                  "static long order_a(long n, long acc) { if (n == 0) return acc * 1000 + choice * 10 + pick; __attribute__((musttail)) return orders[(pick++ & 1)](n - 1, (choice = pick, acc + choice)); }\n"
                  "static long order_b(long n, long acc) { if (n == 0) return acc * 1000 + choice * 10 + pick; __attribute__((musttail)) return orders[(pick++ & 1)](n - 1, (choice = pick, acc + choice + 100)); }\n"
                  "long run(long x)\n"
                  "{\n"
                  "    char mark;\n"
                  "    top = &mark;\n"
                  "    pick = 0;\n"
                  "    choice = 0;\n"
                  "    return step_a(200000 + (x & 15), x) + order_a(6, 0) * 10;\n"
                  "}\n",
    },
    {
        .name = "attributes whose arguments and subjects clang takes, warnings enabled (#4351)",
        .argument = 5,
        .expected = 46,
        .source_path = "tests/tape/attributes/valid.c",
        .loud = true,
    },
    {
        .name = "a brace-elided entry that reaches a string-initialized array zeroes its bytes, static and local (#4366)",
        .argument = 5,
        .expected = 52429526435709,
        .source_path = "tests/tape/initializer-overrides/string-brace-elision.c",
    },
    {
        .name = "a brace-elided entry that reaches a string array a designator partly overrode replaces it (#4366)",
        .argument = 5,
        .expected = -251,
        .source_path = "tests/tape/initializer-overrides/string-designated-then-elided.c",
    },
    {
        .name = "503 chained assignments to array elements, the most the value stack holds (#4485)",
        .argument = 5,
        .expected = 633780,
        .source_path = "tests/tape/operand-overflow/chain-503.c",
    },
    {
        .name = "a variadic list in a local array, with va_end (#4291)",
        .argument = 5,
        .expected = 8,
        .source_path = "tests/tape/variadic-builtins/valid-array.c",
    },
    {
        .name = "a variadic list as a parameter (#4291)",
        .argument = 5,
        .expected = 7,
        .source_path = "tests/tape/variadic-builtins/valid-parameter.c",
    },
    {
        .name = "a variadic list through a typedef, copied (#4291)",
        .argument = 5,
        .expected = 58,
        .source_path = "tests/tape/variadic-builtins/valid-typedef.c",
    },
    {
        .name = "stringized arguments in a table, each asked for after a rising walk past the record boundaries (#4376)",
        .argument = 5,
        .expected = 11095,
        .source_path = "tests/tape/stringify-backward/names.c",
    },
    {
        .name = "aligned typedefs below their types' alignment: sizes, alignments and offsets (#4329)",
        .argument = 3,
        .expected = INT64_C(7347426076305725444),
        .source_path = "tests/tape/aligned-typedef/layout.c",
        .loud = true,
    },
    {
        .name = "loads and stores through aligned typedefs below their types' alignment (#4329)",
        .argument = 3,
        .expected = INT64_C(7505393852796898889),
        .source_path = "tests/tape/aligned-typedef/access.c",
        .loud = true,
    },
    {
        .name = "packed records with unions of unnamed bit-fields keep their layout (#4349)",
        .argument = 5,
        .expected = INT64_C(5630668941954179),
        .source_path = "tests/tape/zero-width-unions/packed.c",
    },
    {
        .name = "unions of only unnamed zero-width or narrow bit-fields lay out as clang's (#4349)",
        .argument = 5,
        .expected = INT64_C(2451372274607333474),
        .source_path = "tests/tape/zero-width-unions/layout.c",
    },
    {
        .name = "members beside a union of unnamed zero-width bit-fields keep their values (#4349)",
        .argument = 5,
        .expected = INT64_C(136376759682178),
        .source_path = "tests/tape/zero-width-unions/runtime.c",
    },
    {
        .name = "forms beside #4333's warnings that both paths compile silently, with warnings enabled",
        .argument = 3,
        .expected = 4294967364,
        .source_path = "tests/tape/warnings/quiet-controls.c",
        .loud = true,
    },
    {
        .name = "float constants just inside each integer bound fold as the host converts them (#4297)",
        .argument = 5,
        .expected = -6161608334357309859,
        .source_path = "tests/tape/float-range/in-range.c",
    },
    {
        .name = "preprocessor addition wraps under -w (#4307)",
        .argument = 5,
        .expected = 47,
        .source_path = "tests/tape/preprocessor-overflow/add.c",
    },
    {
        .name = "preprocessor subtraction wraps under -w (#4307)",
        .argument = 5,
        .expected = 47,
        .source_path = "tests/tape/preprocessor-overflow/subtract.c",
    },
    {
        .name = "preprocessor multiplication wraps under -w (#4307)",
        .argument = 5,
        .expected = 47,
        .source_path = "tests/tape/preprocessor-overflow/multiply.c",
    },
    {
        .name = "preprocessor negation wraps under -w (#4307)",
        .argument = 5,
        .expected = 47,
        .source_path = "tests/tape/preprocessor-overflow/negate.c",
    },
    {
        .name = "preprocessor signed left shift wraps under -w (#4307)",
        .argument = 5,
        .expected = 47,
        .source_path = "tests/tape/preprocessor-overflow/shift-signed.c",
    },
    {
        .name = "preprocessor unsigned left shift wraps under -w (#4307)",
        .argument = 5,
        .expected = 47,
        .source_path = "tests/tape/preprocessor-overflow/shift-unsigned.c",
    },
    {
        .name = "an enum with -1 and UINT32_MAX is 8 bytes, its values kept, in clang's order (#4288)",
        .argument = 7,
        .expected = 8111,
        .source_path = "tests/tape/enum-type/mixed-high-after-negative.c",
    },
    {
        .name = "an enum with UINT32_MAX and -1 is 8 bytes, its values kept, in the other order (#4288)",
        .argument = 7,
        .expected = 8111,
        .source_path = "tests/tape/enum-type/mixed-high-before-negative.c",
    },
    {
        .name = "an enum with -2 and INT_MAX + 1 is 8 bytes; the value kept (#4288)",
        .argument = 7,
        .expected = 8110,
        .source_path = "tests/tape/enum-type/int-max-plus-one.c",
    },
    {
        .name = "an enum with -1 and INT_MAX stays 4 bytes (#4288)",
        .argument = 7,
        .expected = 4110,
        .source_path = "tests/tape/enum-type/int-max-boundary.c",
    },
    {
        .name = "an enum with INT_MIN stays 4 bytes and one below INT_MIN is 8 bytes (#4288)",
        .argument = 7,
        .expected = 481100,
        .source_path = "tests/tape/enum-type/int-min-boundary.c",
    },
    {
        .name = "enumerators take their enum's type once one leaves int, and stay int when all fit (#4288)",
        .argument = 7,
        .expected = 1111110,
        .source_path = "tests/tape/enum-type/enumerator-types.c",
    },
    {
        .name = "an unsigned 8-byte enum's enumerators are unsigned long (#4288)",
        .argument = 7,
        .expected = 8110,
        .source_path = "tests/tape/enum-type/unsigned-long-enumerators.c",
    },
    {
        .name = "conditions clang doesn't question: parenthesized, ^, a negated truth, a cast, under && (#4422)",
        .argument = 3,
        .expected = 733333,
        .source_path = "tests/tape/conditional-precedence/quiet.c",
        .loud = true,
    },
    {
        .name = "preprocessor arithmetic boundaries, unsigned wrap and dead operands stay quiet (#4307)",
        .argument = 5,
        .expected = 47,
        .source_path = "tests/tape/preprocessor-overflow/quiet-controls.c",
        .loud = true,
    },
    {
        .name = "a string-literal macro expanded in an argument that another macro stringizes, and the string predefines (#4347)",
        .argument = 5,
        .expected = 15,
        .source_path = "tests/tape/string-macro/stringize-through-macro.c",
    },
    {
        .name = "address spills preserve a pending condition: branches, SETcc, positive, negative and zero displacements",
        .argument = 5,
        .expected = INT64_C(5),
        .source =
          "struct S\n"
          "{\n"
          "    long x;\n"
          "    int y;\n"
          "    unsigned z;\n"
          "    long a;\n"
          "};\n"
          "long cells[32];\n"
          "struct S record;\n"
          "long value;\n"
          "static __attribute__((noinline)) long add(long* p, long n)\n"
          "{\n"
          "    return *p + n;\n"
          "}\n"
          "static __attribute__((noinline)) long add_int(int* p, long n)\n"
          "{\n"
          "    return *p + n;\n"
          "}\n"
          "static __attribute__((noinline)) long many(long* a, long* b, long* c, long* d, long* e, long* f, long* g, long* h, long n)\n"
          "{\n"
          "    return *a + *b + *c + *d + *e + *f + *g + *h + n;\n"
          "}\n"
          "static __attribute__((noinline)) long check(long* p, struct S* s, long b)\n"
          "{\n"
          "    long want = b < 1 ? value : 0;\n"
          "    long bit = b < 1;\n"
          "    long element = b < 1 ? 17 : 16;\n"
          "    long* q = p + 20;\n"
          "    long errors = 0;\n"
          "    errors += add(&cells[6], b < 1 ? value : 0) != 16 + want;\n"
          "    errors += add(&cells[6], b < 1 ? 729 : 0) != 16 + want;\n"
          "    errors += add(cells + 6, b < 1 ? value : 0) != 16 + want;\n"
          "    errors += add(&record.a, b < 1 ? value : 0) != 13 + want;\n"
          "    errors += add(&p[2], b < 1 ? value : 0) != 16 + want;\n"
          "    errors += add_int(&s->y, b < 1 ? value : 0) != 11 + want;\n"
          "    errors += add(&cells[6], (b < 1) && value) != 16 + bit;\n"
          "    errors += add(&cells[6], (b < 1) || value == 5) != 16 + bit;\n"
          "    errors += (&cells[6])[(b < 1) ? 1 : 0] != element;\n"
          "    errors += add(p - 2, b < 1 ? value : 0) != 12 + want;\n"
          "    errors += add(p + 2 - 2, b < 1 ? value : 0) != 14 + want;\n"
          "    errors += add(p + 20, b < 1 ? value : 0) != 34 + want;\n"
          "    errors += add(q - 20, b < 1 ? value : 0) != 14 + want;\n"
          "    long equal = b == 0;\n"
          "    long unequal = b != 0;\n"
          "    long above = (unsigned long)b > 0;\n"
          "    errors += add(&cells[6], b == 0 ? 1 : 0) != 16 + equal;\n"
          "    errors += add(&cells[6], b != 0 ? 1 : 0) != 16 + unequal;\n"
          "    errors += add(&cells[6], (unsigned long)b > 0 ? 1 : 0) != 16 + above;\n"
          "    long side = 0;\n"
          "    errors += add(&cells[6], (b < 1) && ++side) != 16 + bit;\n"
          "    errors += side != bit;\n"
          "    side = 0;\n"
          "    errors += add(&cells[6], (b < 1) || ++side) != 17;\n"
          "    errors += side != 1 - bit;\n"
          "    /* Eight earlier addresses fill the temporary registers before the compare becomes a value. */\n"
          "    errors += many(&cells[1], &cells[2], &cells[3], &cells[4], &cells[5], &cells[6], &cells[7], &cells[8], b < 1) != 116 + bit;\n"
          "    return errors;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    for (long i = 0; i < 32; i += 1)\n"
          "    {\n"
          "        cells[i] = i + 10;\n"
          "    }\n"
          "    record.y = 11;\n"
          "    record.a = 13;\n"
          "    value = 729;\n"
          "    return x + check(cells + 4, &record, -1) + check(cells + 4, &record, 0) + check(cells + 4, &record, 1);\n"
          "}\n",
        .loud = true,
    },
    {
        .name = "warnings' checks under -w: strings added to, assignments and parentheses as conditions, a dangling else, addresses compared with null; a weak extern declaration in a body",
        .argument = 5,
        .expected = INT64_C(123),
        .source =
          "long run(long x)\n"
          "{\n"
          "    extern long w __attribute__((weak));\n"
          "    const char* s = \"abcdef\" + 2;\n"
          "    long y = 0;\n"
          "    long r = s[1];\n"
          "    long a[2] = { 1, 2 };\n"
          "    long n = 3;\n"
          "    if (y = x - 4)\n"
          "        r += 1;\n"
          "    while (n = n - 1)\n"
          "        r += 2;\n"
          "    do\n"
          "        r += 3;\n"
          "    while ((n == 7));\n"
          "    for (long i = 0; (i == 0); i += 1)\n"
          "        r += 4;\n"
          "    if (x > 1)\n"
          "        if (x > 2)\n"
          "            r += 10;\n"
          "        else\n"
          "            r += 20;\n"
          "    r += &y == 0;\n"
          "    r += a == 0;\n"
          "    return r + y;\n"
          "}\n",
    },
    {
        .name = "pointers const themselves written through, a const record's pointer member's pointee, records with const fields initialized and copied, a pointer const itself's address cast",
        .argument = 5,
        .expected = INT64_C(2707819070),
        .source =
          "struct S { long* p; long n; };\n"
          "struct M { const long m; };\n"
          "union V { struct M s; long i; };\n"
          "struct A { const long a[2]; };\n"
          "typedef long* LP;\n"
          "typedef long* const CLP;\n"
          "static long fill(long a[const 2], long* const out)\n"
          "{\n"
          "    a[0] = 7;\n"
          "    a[1] = a[0] + 1;\n"
          "    *out = a[1];\n"
          "    return a[0];\n"
          "}\n"
          "static long through(const struct S* s)\n"
          "{\n"
          "    s->p[0] += s->n;\n"
          "    return s->p[0];\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long cell = x;\n"
          "    long* const p = &cell;\n"
          "    *p += 1;\n"
          "    const LP q = p;\n"
          "    *q *= 2;\n"
          "    CLP r = q;\n"
          "    r[0] -= 3;\n"
          "    long a[2] = { 0, 0 };\n"
          "    long out = 0;\n"
          "    long r1 = fill(a, &out);\n"
          "    struct S s = { &cell, 10 };\n"
          "    long r2 = through(&s);\n"
          "    struct M m = { x * 3 };\n"
          "    union V v = { { x * 5 } };\n"
          "    struct A ar = { { x, x + 1 } };\n"
          "    struct M copy = m;\n"
          "    long via = **(long* const*)&p + (long)sizeof &p;\n"
          "    return r1 * 1000000 + out * 100000 + r2 * 1000 + copy.m + v.i + ar.a[0] * ar.a[1] + via * 100000000;\n"
          "}\n",
    },
    {
        .name = "strings clang reads unevaluated with simple escapes, a UCN and a stringizing's, among a record's members too, beside evaluated ones with numeric escapes, \\e and a u8 prefix",
        .argument = 5,
        .expected = INT64_C(80149),
        .source =
          "#define S(x) #x\n"
          "_Static_assert(sizeof(\"\\x61\") == 2, \"simple \\\"escapes\\\" \\\\ \\n \\? \\a and \\u00e9 \" S(stringized \"\\x61\"));\n"
          "static long v __attribute__((aligned(sizeof(\"\\x61\\x62\\x63\\x64\\x65\\x66\\x67\\x68\\x69\\x6a\\x6b\\x6c\\x6d\\x6e\\x6f\")))) = 3;\n"
          "long old(long x) __attribute__((deprecated(\"an old \\\"one\\\"\\t\")));\n"
          "struct with_assertion\n"
          "{\n"
          "    _Static_assert(sizeof(\"\\e\") == 2, \"among \\\"members\\\"\");\n"
          "    char c;\n"
          "    long l;\n"
          "};\n"
          "__attribute__((visibility(\"hidden\"))) long helper(long x);\n"
          "long helper(long x)\n"
          "{\n"
          "    return x * 7 + (long)sizeof(u8\"\\101\") + \"\\x41\\102\"[1];\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    _Static_assert(1, \"in a function\" \" \" \"too\");\n"
          "    return helper(x) + v + (long)((unsigned long)&v % 16u) * 1000 + (long)__alignof__(x + 1) * 10000 + (long)sizeof(struct with_assertion) + \"\\e\"[0];\n"
          "}\n",
    },
    {
        .name = "universal character names clang passes in a skipped group: a letter's, in literals and comments, past U+10FFFF, with too few digits",
        .argument = 5,
        .expected = INT64_C(17),
        .source =
          "#if 0\n"
          "\\u00e9 \"\\u0041\" '\\u0041' x\\U00110000 \\u00\n"
          "/* \\u0041 */\n"
          "// \\u0041\n"
          "\"a\\\" \\u0041\"\n"
          "#else\n"
          "const long k = 3;\n"
          "#endif\n"
          "long run(long x)\n"
          "{\n"
          "    return x * k + x / 2;\n"
          "}\n",
    },
    {
        .name = "divisions by objects clang doesn't fold to zero, with warnings: const nonzero ones, run-time initializers, a parameter, a weak one, a tentative one, ones that aren't const",
        .argument = 5,
        .expected = INT64_C(360378),
        .source =
          "const long k = 3;\n"
          "static const int ka[2] = { 0, 4 };\n"
          "const int ek = 6;\n"
          "struct P\n"
          "{\n"
          "    long a;\n"
          "    int m;\n"
          "};\n"
          "static const struct P kp = { 0, 7 };\n"
          "__attribute__((weak)) const int wk = 0;\n"
          "const int tk;\n"
          "static long data[2] = { 9, 0 };\n"
          "long divide(const long d)\n"
          "{\n"
          "    return 840 / d;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    const long n = x + 1;\n"
          "    const long z = 0;\n"
          "    const int la[2] = { 0, (int)x };\n"
          "    const struct P lp = { 0, (int)x + 2 };\n"
          "    long nz = 0;\n"
          "    long r = 1000000 / k + 100000 / ka[1] + 10000 / ek + 1000 / kp.m + 100 / n + z + 70 / la[1] + 7 / lp.m + divide(x) + 1000000 * (ka[0] + lp.a);\n"
          "    if (x > 100)\n"
          "    {\n"
          "        r += x / wk + x / tk;\n"
          "    }\n"
          "    data[1] = x;\n"
          "    nz = x - 1;\n"
          "    return r + 90 / data[1] + 80 / nz;\n"
          "}\n",
        .loud = true,
    },
    {
        .name = "floating values compared for equality with constants clang doesn't question, with warnings",
        .argument = 5,
        .expected = INT64_C(35),
        .source =
          "long run(long x)\n"
          "{\n"
          "    float f = (float)x;\n"
          "    double d = (double)x;\n"
          "    int i = (int)x;\n"
          "    long r = ((double)f) == 0.5;\n"
          "    r += (double)f != 0.25;\n"
          "    r += (long double)d == 0.5L;\n"
          "    r += d != 0.5L;\n"
          "    r += (double)(f + 1.0f) != 2.0;\n"
          "    r += (double)d == 0.1;\n"
          "    r += (double)f + 0.0 == 0.1;\n"
          "    r += (double)i == 0.1;\n"
          "    r += (long double)d < 0.1L;\n"
          "    r += (float)d == 0.5f;\n"
          "    return r * 10 + (long)f;\n"
          "}\n",
        .loud = true,
    },
    {
        .name = "zeros passed for pointer parameters that clang doesn't question, with warnings: literal ones, an operation's for an integer, a variadic one, one in sizeof",
        .argument = 5,
        .expected = INT64_C(145),
        .source =
          "long take(long a, const long *p)\n"
          "{\n"
          "    return p == (const long *)0 ? a : a + *p;\n"
          "}\n"
          "long pick(long n, ...)\n"
          "{\n"
          "    return n;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long r = take(1 - 1, 0) + take(x, (0)) + pick(1, 1 - 1) + (long)sizeof(take(0, 1 - 1));\n"
          "    return r * 10 + take(x, (const long *)(1 - 1));\n"
          "}\n",
        .loud = true,
    },
    {
        .name = "attributes clang takes in a type name, with warnings: a function's noreturn and cdecl, a parameter's unused, may_alias",
        .argument = 5,
        .expected = INT64_C(32),
        .source =
          "long add(long x)\n"
          "{\n"
          "    return x + 3;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    void *p = (void *)add;\n"
          "    long r = ((long (__attribute__((cdecl)) *)(long))p)(x);\n"
          "    r += (long)sizeof(long (*)(long __attribute__((unused)) y));\n"
          "    r += (long)sizeof(long (* __attribute__((may_alias))));\n"
          "    r += (long)sizeof(void (__attribute__((noreturn)) *)(void));\n"
          "    return r;\n"
          "}\n",
        .loud = true,
    },
    {
        .name = "designators in any order that write nothing twice: a table's, a member's before its record's earlier ones, a braced list's zeros written after it, bit-fields' neighbours, an element's after its array's later one, a compound literal's",
        .argument = 5,
        .expected = INT64_C(907),
        .source =
          "struct S { int x, y; };\n"
          "struct P { struct S s; int z; };\n"
          "struct B { unsigned a : 4, b : 4, c : 4; };\n"
          "union U { int i; char c; };\n"
          "struct F { int n; int a[2]; };\n"
          "static struct F f = { .a[1] = 3, .n = 1, .a[0] = 2 };\n"
          "static const int table[4] = { [2] = 20, [0] = 1, 2, [3] = 30 };\n"
          "long run(long x)\n"
          "{\n"
          "    struct P p = { .z = (int)x, .s.y = 3, .s.x = 2 };\n"
          "    struct P q = { .s = { 1 }, .s.y = (int)x };\n"
          "    struct B b = { .b = 1, .a = 2, .c = 3 };\n"
          "    struct S a[2] = { [1].y = 5, [0] = (int)x, 2, 3 };\n"
          "    union U u = { .c = 7 };\n"
          "    int w[3][2] = { [1] = { 1 }, [0] = { 2 }, [2][1] = (int)x };\n"
          "    struct S *c = &(struct S){ .y = (int)x, .x = 4 };\n"
          "    return p.z + p.s.y * 2 + p.s.x * 3 + q.s.x + q.s.y + b.a + b.b * 16 + b.c * 256 + a[0].x + a[0].y + a[1].x + a[1].y + u.c + w[1][0] + w[0][0] + w[2][1] + c->x + c->y + f.n + f.a[1] + f.a[0] + table[0] + table[1] + table[2] + table[3];\n"
          "}\n",
        .loud = true,
    },
    {
        .name = "a function whose transparent union's parameter another declaration makes its first member's type, called with that type",
        .argument = 5,
        .expected = INT64_C(10),
        .source =
          "typedef union\n"
          "{\n"
          "    int *i;\n"
          "    double *d;\n"
          "} D __attribute__((transparent_union));\n"
          "long take(D u);\n"
          "long take(int *i);\n"
          "long take(int *i)\n"
          "{\n"
          "    return *i;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    int k = (int)x;\n"
          "    return x + take(&k);\n"
          "}\n",
        .loud = true,
    },
    {
        .name = "transparent unions' parameters clang takes, with warnings: a const member for a const pointer, a member's type",
        .argument = 5,
        .expected = INT64_C(29),
        .source =
          "struct sa\n"
          "{\n"
          "    int x;\n"
          "};\n"
          "typedef union\n"
          "{\n"
          "    const struct sa *a;\n"
          "    const int *b;\n"
          "} C __attribute__((transparent_union));\n"
          "long take(C c);\n"
          "long run(long x)\n"
          "{\n"
          "    const struct sa s = { 1 };\n"
          "    struct sa t = { 2 };\n"
          "    const int k = 3;\n"
          "    return x + (long)sizeof(take(&s)) + (long)sizeof(take(&t)) + (long)sizeof(take(&k));\n"
          "}\n",
        .loud = true,
    },
    {
        .name = "values that are no objects read: a comma's, a cast's to its own type, a unary +'s, a call's record's and a conditional's members, an assignment's record, a long double cast",
        .argument = 5,
        .expected = INT64_C(321841),
        .source =
          "struct S { long m; long a[2]; };\n"
          "static struct S make(long v)\n"
          "{\n"
          "    struct S s = { v, { v + 1, v + 2 } };\n"
          "    return s;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long y = 0;\n"
          "    long r = (y++, x) * 10 + ((void)0, x);\n"
          "    r += +x;\n"
          "    r += (long)x;\n"
          "    r += make(x).m + make(x).a[1];\n"
          "    make(x).a[0] = 3;\n"
          "    struct S s = make(1);\n"
          "    struct S t = make(2);\n"
          "    r += (x > 3 ? s : t).m * 100 + (x > 3 ? s : t).a[1] * 10000;\n"
          "    r += (s = t).m * 1000;\n"
          "    long double ld = 2.5L;\n"
          "    r += (long)((long double)ld * 2) + (long)+ld;\n"
          "    return r * 10 + y;\n"
          "}\n",
    },
    {
        .name = "initialization of a record with a const member and assignment to its mutable member",
        .argument = 5,
        .expected = INT64_C(8),
        .source =
          "struct S { const long first; long second; };\n"
          "long run(long x)\n"
          "{\n"
          "    struct S source = { x, 2 };\n"
          "    struct S copy = source;\n"
          "    return ({\n"
          "        struct S local = copy;\n"
          "        local.second++;\n"
          "        local.first + local.second;\n"
          "    });\n"
          "}\n",
    },
    {
        .name = "writes through a const pointer and assignment of a record containing pointers to const",
        .argument = 5,
        .expected = INT64_C(10),
        .source =
          "struct S { const long first; };\n"
          "struct T { const long* p; struct S* s; };\n"
          "long run(long x)\n"
          "{\n"
          "    struct S s = { 3 };\n"
          "    struct T a = { &s.first, &s }, b = { &x, &s };\n"
          "    long* const p = &x;\n"
          "    *p += 2;\n"
          "    b = a;\n"
          "    const long* first = b.p;\n"
          "    b.p = &x;\n"
          "    return *first + *b.p;\n"
          "}\n",
    },
    {
        .name = "runtime expressions with precedence warnings suppressed",
        .argument = 5,
        .expected = INT64_C(41),
        .source =
          "long run(long x)\n"
          "{\n"
          "    return (x << 1 + 2) + (x & x - 3 == 2) + (!x == x - 3);\n"
          "}\n",
    },
    {
        .name = "valid sizeof divisions with warnings enabled",
        .argument = 5,
        .expected = INT64_C(13),
        .source =
          "static long sizes[4];\n"
          "long run(long x)\n"
          "{\n"
          "    unsigned long array[3];\n"
          "    long* p = &sizes[0];\n"
          "    return x + (long)(sizeof sizes / sizeof sizes[0])\n"
          "             + (long)(sizeof array / sizeof(double))\n"
          "             + (long)(sizeof p / sizeof(double));\n"
          "}\n",
        .loud = true,
    },
    {
        .name = "operands that aren't evaluated",
        .argument = 5,
        .expected = INT64_C(29),
        .source =
          "long run(long x)\n"
          "{\n"
          "    return x + (long)sizeof(({ long y = x; y; })) + (long)__alignof__(x) + (long)sizeof(int[2]);\n"
          "}\n",
    },
    {
        .name = "logical operators' constants macros wrote, fallthroughs before labels, _Generic's types",
        .argument = 5,
        .expected = INT64_C(10),
        .source =
          "#define BOTH(a) ((a) && 4)\n"
          "#define AND &&\n"
          "#if -1 < 0 && 2u > 1u\n"
          "struct S\n"
          "{\n"
          "    int a : 3;\n"
          "    int : 0;\n"
          "};\n"
          "#endif\n"
          "static long size(struct S* p)\n"
          "{\n"
          "    return p != 0;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long t = 0;\n"
          "    long s = BOTH(x) + (x AND 2) + (x && 1) + (x || 0) + (x && (t = 3)) - size(0);\n"
          "    static long n;\n"
          "    switch (x & 3)\n"
          "    {\n"
          "        case 0:\n"
          "            s += 1;\n"
          "            __attribute__((fallthrough));\n"
          "        case 1:\n"
          "        {\n"
          "            s += 2;\n"
          "            __attribute__((fallthrough));\n"
          "        }\n"
          "        case 2:\n"
          "            s += _Generic(x, long: 4, int: 8, const char*: 16, long*: 32);\n"
          "            break;\n"
          "        default:\n"
          "            break;\n"
          "    }\n"
          "    n = s;\n"
          "    return n + t - 4;\n"
          "}\n",
    },
    {
        .name = "unselected _Generic arms in constants and sizeof, packs that close, variadic pointers, a switch on an integer",
        .argument = 5,
        .expected = INT64_C(42),
        .source =
          "_Static_assert(_Generic(1, int: 1, default: 1 / 0), \"chosen\");\n"
          "#pragma pack(push, 1)\n"
          "struct Packed\n"
          "{\n"
          "    char c;\n"
          "    int i;\n"
          "};\n"
          "#pragma pack(pop)\n"
          "static long count(const char* format, ...)\n"
          "{\n"
          "    return format[0] != 0;\n"
          "}\n"
          "static long pick(long (*f)(const char*, ...), long (*g)(void))\n"
          "{\n"
          "    return f(\"x\") + (g == 0);\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long a[3] = { x, x + 1, x + 2 };\n"
          "    long* p = a + 2;\n"
          "    p -= 1;\n"
          "    signed char s = (signed char)x;\n"
          "    long double l = (long double)x;\n"
          "    long r = _Generic(x, long: 1, default: (long)sizeof(x << 70)) + (long)sizeof(_Generic(x, long: x, default: x >> 70));\n"
          "    switch (x & 3)\n"
          "    {\n"
          "        case 1:\n"
          "            r += 10;\n"
          "            break;\n"
          "        default:\n"
          "            r += 20;\n"
          "            break;\n"
          "    }\n"
          "    return r + *p + s + (long)l + pick(count, 0) + (long)sizeof(struct Packed);\n"
          "}\n",
    },
    {
        // #4804: a runtime long double to a narrow signed int out of range takes the width's indefinite value
        // (m16 for signed char, its low byte), at run(7)'s 7e9, 70000 and 200.
        .name = "a long double to a narrow signed int out of range (#4804)",
        .argument = 7,
        .expected = INT64_C(-63975710383025),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long double a = (long double)x * 1.0e9L;\n"
          "    long double b = (long double)x * 10000.0L;\n"
          "    long double c = b / 350.0L;\n"
          "    long r = x;\n"
          "    r = r * 31 + (int)a;\n"
          "    r = r * 31 + (short)b;\n"
          "    r = r * 31 + (signed char)b;\n"
          "    r = r * 31 + (signed char)c;\n"
          "    return r;\n"
          "}\n",
    },
    {
        // #4848: a runtime long double to an unsigned char/short past the next signed width takes that width's
        // indefinite value (low bits 0), at run(7)'s 70000 and 200.
        .name = "a long double to an unsigned char/short out of range (#4848)",
        .argument = 7,
        .expected = INT64_C(139498071),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long double b = (long double)x * 10000.0L;\n"
          "    long double c = b / 350.0L;\n"
          "    long r = x;\n"
          "    r = r * 31 + (unsigned short)b;\n"
          "    r = r * 31 + (unsigned char)b;\n"
          "    r = r * 31 + (unsigned char)c;\n"
          "    r = r * 31 + (unsigned short)c;\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "declarations in a block that agree, va_arg of a va_list, prefetch and assume hints",
        .argument = 5,
        .expected = INT64_C(21),
        .source =
          "static long helper(long);\n"
          "static long sum(int count, ...)\n"
          "{\n"
          "    __builtin_va_list list;\n"
          "    __builtin_va_start(list, count);\n"
          "    long total = 0;\n"
          "    for (int i = 0; i < count; i++)\n"
          "    {\n"
          "        total += __builtin_va_arg(list, long);\n"
          "    }\n"
          "    __builtin_va_end(list);\n"
          "    return total;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long helper(long);\n"
          "    extern long run(long);\n"
          "    __builtin_prefetch(&x, 0, 3);\n"
          "    __builtin_assume(x > 0);\n"
          "    return helper(x) + sum(3, x, x, 1L);\n"
          "}\n"
          "static long helper(long v)\n"
          "{\n"
          "    return v * 2;\n"
          "}\n",
    },
    {
        .name = "builtin floating constants and hints with valid arguments",
        .argument = 21,
        .expected = INT64_C(55),
        .source =
          "static double infinity = __builtin_inf();\n"
          "static float quiet_nan = __builtin_nanf(\"\");\n"
          "long run(long x)\n"
          "{\n"
          "    int values[2] = { 1, 2 };\n"
          "    __builtin_prefetch(values, 0, 3);\n"
          "    __builtin_prefetch(0);\n"
          "    __sync_synchronize();\n"
          "    if (x < 0) __builtin_trap();\n"
          "    return __builtin_clz((unsigned int)x) + __builtin_popcount((unsigned int)x)\n"
          "         + (__builtin_bswap32((unsigned int)x) >> 24)\n"
          "         + (infinity > 1e100) + __builtin_isnan(quiet_nan)\n"
          "         + __builtin_isnan(__builtin_nan(\"\")) + __builtin_isnan(__builtin_nanl(\"\"));\n"
          "}\n",
    },
    {
        .name = "integers converted to float with one rounding (#4208): constants just above, at and below the midpoints between floats, signed and unsigned, static initializers and the same values at run time",
        .argument = 3,
        .expected = INT64_C(40746),
        .source =
          "static float folded = (float)0x4000004000000001LL;\n"
          "static float folded_unsigned = (float)0x8000008000000001ULL;\n"
          "static int above(long n)\n"
          "{\n"
          "    return (float)n > 0x1p62f;\n"
          "}\n"
          "static int above_unsigned(unsigned long n)\n"
          "{\n"
          "    return (float)n > 0x1p63f;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long r = (float)0x4000004000000001LL > 0x1p62f;\n"
          "    r = r * 2 + ((float)0x4000004000000000LL > 0x1p62f);\n"
          "    r = r * 2 + ((float)0x4000003fffffffffLL > 0x1p62f);\n"
          "    r = r * 2 + ((float)0x400000c000000000LL == 0x1.000004p62f);\n"
          "    r = r * 2 + ((float)0x400000bfffffffffLL == 0x1.000002p62f);\n"
          "    r = r * 2 + ((float)-0x4000004000000001LL < -0x1p62f);\n"
          "    r = r * 2 + ((float)0x8000008000000001ULL > 0x1p63f);\n"
          "    r = r * 2 + ((float)0x8000008000000000ULL > 0x1p63f);\n"
          "    r = r * 2 + ((float)0xffffff7fffffffffULL == 0x1.fffffep63f);\n"
          "    r = r * 2 + ((float)0xffffff8000000000ULL == 0x1p64f);\n"
          "    r = r * 2 + (folded > 0x1p62f) + (folded_unsigned > 0x1p63f) * 2;\n"
          "    r = r * 4 + above(0x4000004000000000L + x) + above(0x4000004000000000L - x) * 2;\n"
          "    r = r * 4 + above_unsigned(0x8000008000000000UL + (unsigned long)x) + above_unsigned(0x8000008000000000UL - (unsigned long)x) * 2;\n"
          "    r = r * 2 + ((double)0x4000004000000001LL > 0x1.000004p62);\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "NaN builtins' payload strings as clang reads them (#4209): decimal, octal, binary and hexadecimal, masked below the quiet bit, of a float, a double and a long double",
        .argument = 3,
        .expected = INT64_C(7100076349459057471),
        .source =
          "static double folded = __builtin_nan(\"0x42\");\n"
          "static float folded_float = __builtin_nanf(\"010\");\n"
          "static long double folded_long = __builtin_nanl(\"0b101\");\n"
          "static unsigned long dbits(double d)\n"
          "{\n"
          "    union { double d; unsigned long u; } v;\n"
          "    v.d = d;\n"
          "    return v.u;\n"
          "}\n"
          "static unsigned long fbits(float f)\n"
          "{\n"
          "    union { float f; unsigned int u; } v;\n"
          "    v.f = f;\n"
          "    return v.u;\n"
          "}\n"
          "static unsigned long lbits(long double l)\n"
          "{\n"
          "    union { long double l; unsigned long u[2]; } v;\n"
          "    v.u[1] = 0;\n"
          "    v.l = l;\n"
          "    return v.u[0] ^ ((v.u[1] & 0xffff) << 3);\n"
          "}\n"
          "static unsigned long mix(unsigned long h, unsigned long bits)\n"
          "{\n"
          "    return (h ^ bits) * 0x100000001b3UL;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    union { double x; unsigned long bits; } u = { __builtin_nan(\"0x42\") };\n"
          "    unsigned long h = u.bits & 255;\n"
          "    h = mix(h, dbits(folded)) + mix(h, fbits(folded_float)) + mix(h, lbits(folded_long));\n"
          "    h = mix(h, dbits(__builtin_nan(\"\")));\n"
          "    h = mix(h, dbits(__builtin_nan(\"0X7fFfF\")));\n"
          "    h = mix(h, dbits(__builtin_nan(\"0B11\")));\n"
          "    h = mix(h, dbits(__builtin_nan(\"0o17\")));\n"
          "    h = mix(h, dbits(__builtin_nan(\"00\")));\n"
          "    h = mix(h, dbits(__builtin_nan(\"0\")));\n"
          "    h = mix(h, dbits(__builtin_nan(\"123456789\")));\n"
          "    h = mix(h, dbits(__builtin_nan(\"0xffffffffffffffffffff\")));\n"
          "    h = mix(h, dbits(__builtin_nan(\"0x\" \"8000000000042\")));\n"
          "    h = mix(h, fbits(__builtin_nanf(\"0x42\")));\n"
          "    h = mix(h, fbits(__builtin_nanf(\"0xffffffff\")));\n"
          "    h = mix(h, fbits(__builtin_nanf(\"4194305\")));\n"
          "    h = mix(h, lbits(__builtin_nanl(\"0x42\")));\n"
          "    h = mix(h, lbits(__builtin_nanl(\"0xffffffffffffffff\")));\n"
          "    h = mix(h, lbits(__builtin_nanl(\"\")));\n"
          "    h = mix(h, dbits((double)__builtin_nanf(\"0x42\")));\n"
          "    h = mix(h, fbits((float)__builtin_nan(\"0x4000000000\")));\n"
          "    h = mix(h, dbits(x > 0 ? __builtin_nan(\"7\") : 1.0));\n"
          "    return (long)(h >> 1) + (long)(u.bits & 255) * 0;\n"
          "}\n",
    },
    {
        // #4122: the issue's three operands answer 1; what the path answers is what clang and the full pipeline answer,
        // in code, in a static initializer and in case labels.
        .name = "__builtin_constant_p of constants, a string literal, a parameter, a local, addresses and pointers",
        .argument = 2,
        .expected = INT64_C(1892383),
        .source =
          "#define CHOOSE(e, other) (__builtin_constant_p(e) ? (e) : (other))\n"
          "static int table[4];\n"
          "static char* names;\n"
          "static long folded = __builtin_constant_p(\"abc\") + __builtin_constant_p(1 ? 2 : table[0]) * 2 + __builtin_constant_p(&table[1]) * 4;\n"
          "long run(long x)\n"
          "{\n"
          "    int local = (int)x;\n"
          "    long r = __builtin_constant_p(\"abc\");\n"
          "    r += __builtin_constant_p(1.0 / 3) * 2;\n"
          "    r += __builtin_constant_p(1 ? 2 : x) * 4;\n"
          "    r += __builtin_constant_p((char *)0) * 8;\n"
          "    r += __builtin_constant_p(sizeof(x) + 'a') * 16;\n"
          "    r += __builtin_constant_p(x) * 32;\n"
          "    r += __builtin_constant_p(local) * 64;\n"
          "    r += __builtin_constant_p(&local) * 128;\n"
          "    r += __builtin_constant_p(table) * 256;\n"
          "    r += __builtin_constant_p(&table[1]) * 512;\n"
          "    r += __builtin_constant_p(run) * 1024;\n"
          "    r += __builtin_constant_p(names) * 2048;\n"
          "    switch (x)\n"
          "    {\n"
          "        case __builtin_constant_p(x):\n"
          "            r += 4096;\n"
          "            break;\n"
          "        case 1 + __builtin_constant_p(0 && x):\n"
          "            r += 8192;\n"
          "            break;\n"
          "    }\n"
          "    return r + folded * 16384 + CHOOSE(6, 1) * 131072 + CHOOSE(local, 1) * 1048576;\n"
          "}\n",
        .loud = true,
    },
    {
        // #4122: clang's -Wunsequenced doesn't look inside __builtin_constant_p's argument, which isn't evaluated.
        .name = "__builtin_constant_p of an object an increment beside it modifies, without -w",
        .argument = 5,
        .expected = INT64_C(16),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long y = x++ + __builtin_constant_p(x);\n"
          "    return y * 2 + x + __builtin_constant_p(y);\n"
          "}\n",
        .loud = true,
    },
    {
        .name = "an array parameter's element size, a pointer's size apart from memory functions",
        .argument = 5,
        .expected = INT64_C(21),
        .source =
          "static long first(long values[4], long* p)\n"
          "{\n"
          "    long copy[2] = { values[0], *p };\n"
          "    *p = 0;\n"
          "    return copy[1] + (long)sizeof(values[0]) + (long)sizeof(p);\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long values[4] = { x, x, x, x };\n"
          "    long y = x;\n"
          "    return first(values, &y) + y;\n"
          "}\n",
    },
    {
        .name = "typedefs named again with the same type, enumerators in a block, a flexible struct as the last member",
        .argument = 5,
        .expected = INT64_C(25),
        .source =
          "typedef long Row[3];\n"
          "typedef long Row[3];\n"
          "typedef long (*Getter)(long);\n"
          "typedef long (*Getter)(long);\n"
          "enum Small\n"
          "{\n"
          "    ONE = 1,\n"
          "    TWO\n"
          "};\n"
          "struct S\n"
          "{\n"
          "    long n;\n"
          "    long a[];\n"
          "};\n"
          "struct P\n"
          "{\n"
          "    long before;\n"
          "    struct S s;\n"
          "};\n"
          "long run(long x)\n"
          "{\n"
          "    enum Inner\n"
          "    {\n"
          "        TWO_INNER = TWO + 1\n"
          "    };\n"
          "    Row row = { x, ONE, TWO_INNER };\n"
          "    return row[0] + row[1] + row[2] + (long)sizeof(struct P);\n"
          "}\n",
    },
    {
        .name = "constants' parentheses, a null object in dead code, an atomic exchange, a member's offset from null",
        .argument = 5,
        .expected = INT64_C(25),
        .source =
          "struct S\n"
          "{\n"
          "    long a;\n"
          "    long b;\n"
          "};\n"
          "enum E\n"
          "{\n"
          "    PARENTHESIZED = (1 < 2) & 3,\n"
          "    BOTH = 1 < 2 & 3 < 4,\n"
          "    SHIFTED = (1 + 1) << 2\n"
          "};\n"
          "long run(long x)\n"
          "{\n"
          "    long y = x;\n"
          "    if (0)\n"
          "    {\n"
          "        *(long*)0 = 1;\n"
          "    }\n"
          "    long old = __atomic_exchange_n(&y, 2, 5);\n"
          "    (void)old;\n"
          "    return x + PARENTHESIZED + BOTH + SHIFTED + y + (long)&((struct S*)0)->b;\n"
          "}\n",
    },
    {
        .name = "empty member declarations",
        .argument = 5,
        .expected = INT64_C(77),
        .source =
          "struct S\n"
          "{\n"
          "    ;\n"
          "    char a[63];\n"
          "    ;\n"
          "    unsigned long n;\n"
          "    ;\n"
          "};\n"
          "long run(long x)\n"
          "{\n"
          "    struct S s;\n"
          "    s.n = (unsigned long)x;\n"
          "    return (long)sizeof(struct S) + (long)s.n;\n"
          "}\n",
    },
    {
        .name = "nested ifs whose elses are their own",
        .argument = 5,
        .expected = INT64_C(4),
        .source =
          "long run(long x)\n"
          "{\n"
          "    if (x > 1)\n"
          "        if (x > 9)\n"
          "            x += 1;\n"
          "        else\n"
          "            x -= 1;\n"
          "    else\n"
          "        x = 0;\n"
          "    if (x > 1)\n"
          "    {\n"
          "        if (x > 9)\n"
          "            x += 1;\n"
          "        else\n"
          "            x += 0;\n"
          "    }\n"
          "    return x;\n"
          "}\n",
    },
    {
        .name = "an object compared with a cast of itself",
        .argument = 5,
        .expected = INT64_C(6),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long long t = x;\n"
          "    return x + ((long long)(long)t != t) + ((long)t == x);\n"
          "}\n",
    },
    {
        .name = "an object's address as a _Bool in a static initializer",
        .argument = 5,
        .expected = INT64_C(6),
        .source =
          "static long s;\n"
          "static const _Bool b = (_Bool)&s;\n"
          "long run(long x)\n"
          "{\n"
          "    return x + b + s;\n"
          "}\n",
    },
    {
        .name = "bit-fields in 8-byte units",
        .argument = 5,
        .expected = INT64_C(-9894703904865),
        .source =
          "struct S\n"
          "{\n"
          "    unsigned long a : 40;\n"
          "    long b : 23;\n"
          "    unsigned long c : 1;\n"
          "    long d : 40;\n"
          "    unsigned long e : 32;\n"
          "    long f : 32;\n"
          "    char g;\n"
          "    unsigned long long h : 63;\n"
          "};\n"
          "long run(long x)\n"
          "{\n"
          "    struct S s = { 0 };\n"
          "    s.a = (unsigned long)x * 0x1234567u;\n"
          "    s.b = -x * 1000;\n"
          "    s.c = (unsigned long)x;\n"
          "    s.d = -x * 0x10000000L;\n"
          "    s.e = 0xfffffff0u + (unsigned)x;\n"
          "    s.f = -2147483647 - 1 + (int)x;\n"
          "    s.g = (char)x;\n"
          "    s.h = 0x7fffffffffffffffULL - (unsigned long long)x;\n"
          "    s.a += 3;\n"
          "    s.b -= 7;\n"
          "    s.d++;\n"
          "    long r = (long)s.a + s.b + (long)s.c + s.d + (long)s.e + s.f + s.g + (long)(s.h >> 20);\n"
          "    s.a = ~(unsigned long)x;\n"
          "    s.d = 0x7fffffffffffffffL - x;\n"
          "    r ^= (long)s.a;\n"
          "    r ^= s.d;\n"
          "    r += sizeof(struct S);\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "_Generic uses a bit-field's declared type without promoting it",
        .argument = 5,
        .expected = INT64_C(7653991765),
        .source =
          "#define TYPE(e) _Generic((e), _Bool: 1, unsigned char: 3, unsigned short: 5, int: 6, unsigned int: 7, unsigned long: 9, default: 0)\n"
          "struct S\n"
          "{\n"
          "    unsigned int u3 : 3;\n"
          "    int i5 : 5;\n"
          "    unsigned short us4 : 4;\n"
          "    unsigned char uc2 : 2;\n"
          "    unsigned long ul40 : 40;\n"
          "    unsigned long ul20 : 20;\n"
          "    _Bool b : 1;\n"
          "    unsigned int u32 : 32;\n"
          "};\n"
          "long run(long x)\n"
          "{\n"
          "    struct S s = { 0 };\n"
          "    const struct S *p = &s;\n"
          "    return TYPE(s.u3) * 1000000000L + TYPE(s.i5) * 100000000L + TYPE(p->us4) * 10000000L +\n"
          "           TYPE(s.uc2) * 1000000L + TYPE(s.ul40) * 100000L + TYPE(s.ul20) * 10000L +\n"
          "           TYPE(s.b) * 1000L + TYPE(s.u32) * 100L + TYPE(s.u3 + 0) * 10L + x;\n"
          "}\n",
    },
    {
        .name = "_Generic keeps const and volatile within a pointer type",
        .argument = 5,
        .expected = INT64_C(255),
        .source =
          "typedef int* Pointer;\n"
          "typedef int Pair[2];\n"
          "static int read(int* const p) { return *p; }\n"
          "long run(long n)\n"
          "{\n"
          "    int x = (int)n;\n"
          "    volatile int y = 6;\n"
          "    int* p = &x;\n"
          "    Pointer const fixed = p;\n"
          "    Pointer volatile varying = p;\n"
          "    volatile int* v = &y;\n"
          "    int* const* nested = &fixed;\n"
          "    int** plain = &p;\n"
          "    int (*call)(int*) = read;\n"
          "    volatile Pair a = { 1, 2 };\n"
          "    return _Generic(v, volatile int*: 1, int*: 0) +\n"
          "           _Generic(nested, int* const*: 2, int**: 0) +\n"
          "           _Generic(plain, int* const*: 0, int**: 4) +\n"
          "           _Generic(*nested, int*: 8, default: 0) +\n"
          "           _Generic(&varying, int* volatile*: 16, int**: 0) +\n"
          "           _Generic(n ? v : (const int*)p, const volatile int*: 32, default: 0) +\n"
          "           64 * (call(*nested) == n && *v == 6) +\n"
          "           _Generic(&a, volatile int (*)[2]: 128, int (*)[2]: 0);\n"
          "}\n",
    },
    {
        .name = "volatile objects: a volatile record's copy and members, a pointer to volatile in _Generic, const volatile zeros no division warns of",
        .argument = 5,
        .expected = INT64_C(40524),
        .source =
          "struct S { int a; volatile int b; };\n"
          "static volatile int g = 5;\n"
          "static const volatile int seven = 7;\n"
          "static const volatile int nothing = 0;\n"
          "static int pick(volatile int *p)\n"
          "{\n"
          "    return _Generic(p, volatile int *: 1, int *: 3, default: 2);\n"
          "}\n"
          "static int pick2(void)\n"
          "{\n"
          "    return _Generic(g, int: 10, default: 20);\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    volatile int t = (int)x;\n"
          "    t *= 3;\n"
          "    t += g;\n"
          "    struct S s = { 1, 2 };\n"
          "    volatile struct S vs = s;\n"
          "    s.b += vs.a + vs.b;\n"
          "    volatile int *p = &t;\n"
          "    int sum = *p + *p;\n"
          "    int quotient = (int)x / (seven - 6);\n"
          "    const volatile int zero = 0;\n"
          "    int c = x > 3 ? zero + 1 : zero + 2;\n"
          "    if (x < 0)\n"
          "    {\n"
          "        c = (int)x / zero + (int)x / nothing;\n"
          "    }\n"
          "    return sum * 1000 + s.b * 100 + pick(p) + pick2() + quotient + seven + c;\n"
          "}\n",
        .loud = true,
    },
    {
        .name = "tentative definitions of arrays without their sizes, completed by later declarations (musl's towctrans.c)",
        .argument = 5,
        .expected = INT64_C(3303),
        .source =
          "static const unsigned char tab[];\n"
          "static const int rules[];\n"
          "static long counts[];\n"
          "static int look(int i)\n"
          "{\n"
          "    counts[i] += 1;\n"
          "    return tab[i] + rules[i];\n"
          "}\n"
          "static const unsigned char tab[] = { 1, 2, 3 };\n"
          "static const int rules[3] = { 10, 20, 30 };\n"
          "static long counts[4];\n"
          "long run(long x)\n"
          "{\n"
          "    return look((int)x % 3) * 100 + tab[2] + counts[3];\n"
          "}\n",
    },
    {
        .name = "arithmetic, shifts, unary operators and conditionals keep long long rank",
        .argument = 5,
        .expected = 0,
        .source =
          "#define WRONG(e, T, n) _Generic((e), T: 0L, default: 1L << (n))\n"
          "enum Wide { WIDE = 1UL << 42 };\n"
          "long run(long x)\n"
          "{\n"
          "    unsigned u = (unsigned)x;\n"
          "    int i = (int)x;\n"
          "    unsigned long ul = (unsigned long)x + 1;\n"
          "    long l = x + 2;\n"
          "    const unsigned long long ull = (unsigned long long)x + 3;\n"
          "    const long long ll = x + 4;\n"
          "    enum Wide en = WIDE;\n"
          "    return WRONG(u + 0ULL, unsigned long long, 0) | WRONG(0ULL + u, unsigned long long, 1) |\n"
          "           WRONG(i + ll, long long, 2) | WRONG(l + ll, long long, 3) | WRONG(ul + ll, unsigned long long, 4) |\n"
          "           WRONG(l + ull, unsigned long long, 5) | WRONG(ul - ull, unsigned long long, 6) |\n"
          "           WRONG(ll * 2, long long, 7) | WRONG(ll / 2, long long, 8) | WRONG(ull % 2, unsigned long long, 9) |\n"
          "           WRONG(ll & 3L, long long, 10) | WRONG(ull << 1, unsigned long long, 11) | WRONG(l >> 1ULL, long, 12) |\n"
          "           WRONG(-ll, long long, 13) | WRONG(~ull, unsigned long long, 14) | WRONG(+ll, long long, 15) |\n"
          "           WRONG(i ? ll : ull, unsigned long long, 16) | WRONG(i ? ul : ll, unsigned long long, 17) |\n"
          "           WRONG(1 ? l : ll, long long, 18) | WRONG(0 ? ull : ul, unsigned long long, 19) |\n"
          "           WRONG(1LL + 2L, long long, 20) | WRONG(1ULL + 2UL, unsigned long long, 21) |\n"
          "           WRONG(1LL << 1, long long, 22) | WRONG(1UL << 1ULL, unsigned long, 23) |\n"
          "           WRONG(u + 0UL, unsigned long, 24) | WRONG(i ? en : ull, unsigned long long, 25);\n"
          "}\n",
    },
    {
        .name = "printf length modifiers see the rank of the expression and receive its value",
        .argument = 5,
        .expected = 21,
        .source =
          "static long check(const char* fmt, ...) __attribute__((format(printf, 1, 2)));\n"
          "static long check(const char* fmt, ...)\n"
          "{\n"
          "    __builtin_va_list ap;\n"
          "    __builtin_va_start(ap, fmt);\n"
          "    long first = (long)__builtin_va_arg(ap, unsigned long long);\n"
          "    long second = (long)__builtin_va_arg(ap, long long);\n"
          "    long third = (long)__builtin_va_arg(ap, unsigned long);\n"
          "    __builtin_va_end(ap);\n"
          "    return first + second + third + (fmt[0] == '%');\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    unsigned u = (unsigned)x;\n"
          "    long long ll = x + 5;\n"
          "    return check(\"%llx %lld %lx\", u + 0ULL, x ? ll : x, u + 0UL);\n"
          "}\n",
    },
    {
        .name = "a static initializer of bit-fields in 8-byte units",
        .argument = 5,
        .expected = INT64_C(9475356826),
        .source =
          "struct T\n"
          "{\n"
          "    unsigned long a : 40;\n"
          "    long b : 23;\n"
          "    long d : 40;\n"
          "    unsigned long long e : 63;\n"
          "};\n"
          "static struct T t = { 0x123456789aUL, -5, -0x1000000000L, 0x7000000000000001ULL };\n"
          "long run(long x)\n"
          "{\n"
          "    return (long)t.a + t.b + t.d + (long)(t.e >> 40) + x;\n"
          "}\n",
    },
    {
        .name = "_Bool bit-fields given values other than 0 and 1",
        .argument = 5,
        .expected = INT64_C(5111517),
        .source =
          "struct Q\n"
          "{\n"
          "    _Bool g : 1;\n"
          "    unsigned a : 3;\n"
          "    _Bool h : 1;\n"
          "};\n"
          "static struct Q q = { 2, 5, 4 };\n"
          "long run(long x)\n"
          "{\n"
          "    struct Q s = { 0 };\n"
          "    s.g = x & 6;\n"
          "    s.a = 7;\n"
          "    s.h = (int)x * 2;\n"
          "    s.g += 2;\n"
          "    return x * 100 + s.g * 10 + s.a + s.h * 1000 + q.g * 10000 + q.h * 100000 + q.a * 1000000;\n"
          "}\n",
    },
    {
        .name = "packed bit-fields across up to eight bytes",
        .argument = 5,
        .expected = INT64_C(-366),
        .source =
          "struct __attribute__((packed)) Big{char head;unsigned long long a:51,b:40;signed long long c:60;unsigned d:25;char tail;};int tested(int n){struct Big v[2]={{1,2,3,-4,5,6},{7,0x123456789abcdULL,0x89abcdef01ULL,-1,0x1234567,8}};struct Big*p=&v[1];p->c=-0x123456789abcdLL*n;p->b+=p->d;p->d^=n;p->c++;return v[0].c+p->head+p->tail+(int)(p->a%997)+(int)(p->b%1009)+(int)(p->c%1013)+(int)(p->d%1021);}long run(long x)\n"
          "{\n"
          "    return tested((int)x);\n"
          "}\n",
    },
    {
        .name = "loop hints before loops",
        .argument = 10,
        .expected = INT64_C(60),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long s = 0;\n"
          "#pragma clang loop unroll(disable)\n"
          "#pragma clang loop vectorize(enable) vectorize_width(4)\n"
          "    for (long i = 0; i < x; i++) s += i;\n"
          "    long n = x;\n"
          "#pragma clang loop interleave_count(2)\n"
          "    while (n-- > 0) s += 1;\n"
          "    return s + x / 2;\n"
          "}\n",
    },
    {
        .name = "precedence",
        .argument = 17,
        .expected = INT64_C(195),
        .source =
          "long run(long x)\n"
          "{\n"
          "    return x * 3 + 7 / 2 - (x % 5) * -2 + (x << 2 | 1) - (x >> 1 & 3) + (x ^ 0x55);\n"
          "}\n",
    },
    {
        .name = "unsigned wrap and shifts",
        .argument = 123456789,
        .expected = INT64_C(-3586553499381584261),
        .source =
          "long run(long x)\n"
          "{\n"
          "    unsigned int u = (unsigned int)x * 2654435761u;\n"
          "    unsigned long w = (unsigned long)x * 0x9e3779b97f4a7c15ul;\n"
          "    return (long)(u >> 7) ^ (long)(u << 3) ^ (long)(w >> 33) ^ (long)(w << 5);\n"
          "}\n",
    },
    {
        .name = "narrow conversions",
        .argument = 1000003,
        .expected = INT64_C(-6211876924),
        .source =
          "long run(long x)\n"
          "{\n"
          "    signed char c = (signed char)(x * 37);\n"
          "    unsigned char uc = (unsigned char)(x * 41);\n"
          "    short s = (short)(x * 12345);\n"
          "    unsigned short us = (unsigned short)(x * 54321);\n"
          "    int i = (int)(x * 1000003);\n"
          "    unsigned int ui = (unsigned int)(x * 3000000019u);\n"
          "    return c + uc * 3 + s * 5 + us * 7 + (long)i * 11 + (long)ui * 13;\n"
          "}\n",
    },
    {
        .name = "comparisons and logic",
        .argument = 42,
        .expected = INT64_C(731904),
        .source =
          "static int calls;\n"
          "static int bump(int v)\n"
          "{\n"
          "    calls += 1;\n"
          "    return v;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long r = 0;\n"
          "    r += (x > 41) + (x >= 42) * 2 + (x < 43) * 4 + (x <= 41) * 8 + (x == 42) * 16 + (x != 42) * 32;\n"
          "    r += (bump(0) && bump(1)) * 64;\n"
          "    r += (bump(1) || bump(1)) * 128;\n"
          "    r += (bump(1) && bump(0)) * 256;\n"
          "    r += (!x) * 512 + (!!x) * 1024;\n"
          "    unsigned int u = (unsigned int)-1;\n"
          "    r += (u > 0) * 2048 + ((int)u < 0) * 4096 + (-1 < 0u) * 8192;\n"
          "    return r * 100 + calls;\n"
          "}\n",
    },
    {
        .name = "conditional operator",
        .argument = 9,
        .expected = INT64_C(21828),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long a = x > 5 ? x < 8 ? 1 : x == 9 ? 2 : 3 : 4;\n"
          "    long b = x & 1 ? x * 2 : x / 2;\n"
          "    long c = (x > 100 ? a : b) + (x ? 10 : 20);\n"
          "    return a * 10000 + b * 100 + c;\n"
          "}\n",
    },
    {
        .name = "32-bit conditionals whose register keeps an upper half, widened",
        .argument = 1000003,
        .expected = INT64_C(884553818),
        .source =
          "static long wide(long u, long v)\n"
          "{\n"
          "    return u * 3 - v;\n"
          "}\n"
          "/* The second arm a long narrowed, already in the result's register. */\n"
          "static long stored(long a, long b, int k)\n"
          "{\n"
          "    long y = (k == 12345 ? (unsigned)-46 : (unsigned)wide(a, b));\n"
          "    return y;\n"
          "}\n"
          "/* The first arm a negative constant, the result 32 bits. */\n"
          "static long negative_first(int k, unsigned u)\n"
          "{\n"
          "    long y = k == -9 ? -46 : u;\n"
          "    return y;\n"
          "}\n"
          "static unsigned long int_result(int k, int i)\n"
          "{\n"
          "    return (unsigned long)(unsigned)(k == -9 ? -1 : i);\n"
          "}\n"
          "static long int_second(long a, long b, int k)\n"
          "{\n"
          "    return (long)(unsigned long)(unsigned)(k == -9 ? 5 : (int)wide(a, b));\n"
          "}\n"
          "static long narrowed_sum(long a, long b, int k, unsigned u)\n"
          "{\n"
          "    long y = k == -9 ? u : (unsigned)(a + b);\n"
          "    return y;\n"
          "}\n"
          "static long compared(int k, unsigned u)\n"
          "{\n"
          "    return (k == -9 ? -46 : u) > 4000000000L;\n"
          "}\n"
          "static long both_calls(long a, long b, int k)\n"
          "{\n"
          "    long y = 0;\n"
          "    y = k == -9 ? (unsigned)wide(a, b) : (unsigned)wide(b, a);\n"
          "    return y * 2;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    unsigned long r = 0;\n"
          "    r = r * 31 + (unsigned long)stored(-x, -13, -9);\n"
          "    r = r * 31 + (unsigned long)stored(x, 5, 12345);\n"
          "    r = r * 31 + (unsigned long)negative_first(-9, (unsigned)x);\n"
          "    r = r * 31 + (unsigned long)negative_first(4, 3000000000u + (unsigned)x);\n"
          "    r = r * 31 + int_result(-9, (int)x);\n"
          "    r = r * 31 + int_result(3, (int)-x);\n"
          "    r = r * 31 + (unsigned long)int_second(-x, x, 3);\n"
          "    r = r * 31 + (unsigned long)narrowed_sum(-2 * x, x / 2, 4, 0);\n"
          "    r = r * 31 + (unsigned long)compared(-9, 1);\n"
          "    r = r * 31 + (unsigned long)both_calls(x, -x, 3);\n"
          "    return (long)(r % 1000000007ul);\n"
          "}\n",
    },
    {
        .name = "while loop",
        .argument = 27,
        .expected = INT64_C(111),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long steps = 0;\n"
          "    while (x != 1)\n"
          "    {\n"
          "        x = x & 1 ? 3 * x + 1 : x / 2;\n"
          "        steps += 1;\n"
          "    }\n"
          "    return steps;\n"
          "}\n",
    },
    {
        .name = "for loops with break and continue",
        .argument = 50,
        .expected = INT64_C(65452),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long sum = 0;\n"
          "    for (long i = 0; i < x; i += 1)\n"
          "    {\n"
          "        if (i % 3 == 0)\n"
          "        {\n"
          "            continue;\n"
          "        }\n"
          "        for (long j = i; j > 0; j -= 1)\n"
          "        {\n"
          "            if (j * j > 5 * i)\n"
          "            {\n"
          "                continue;\n"
          "            }\n"
          "            if (j == 2)\n"
          "            {\n"
          "                break;\n"
          "            }\n"
          "            sum += i * j;\n"
          "        }\n"
          "        if (sum > 100000)\n"
          "        {\n"
          "            break;\n"
          "        }\n"
          "    }\n"
          "    return sum;\n"
          "}\n",
    },
    {
        .name = "do while",
        .argument = 12345,
        .expected = INT64_C(543215),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long digits = 0;\n"
          "    long reversed = 0;\n"
          "    do\n"
          "    {\n"
          "        reversed = reversed * 10 + x % 10;\n"
          "        x /= 10;\n"
          "        digits += 1;\n"
          "    } while (x != 0);\n"
          "    return reversed * 10 + digits;\n"
          "}\n",
    },
    {
        .name = "sparse switch",
        .argument = 7,
        .expected = INT64_C(2187610),
        .source =
          "static long pick(long v)\n"
          "{\n"
          "    long r = 0;\n"
          "    switch (v)\n"
          "    {\n"
          "        case -5: r += 1;\n"
          "        case 0: r += 10; break;\n"
          "        case 1000: r += 100; break;\n"
          "        case 70000: r += 1000;\n"
          "        case 7: r += 10000;\n"
          "        default: r += 100000; break;\n"
          "        case 123456789: r = 7; break;\n"
          "    }\n"
          "    return r;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    return pick(x) + pick(-5) * 3 + pick(1000) * 5 + pick(70000) * 7 + pick(123456789) * 11 + pick(4) * 13;\n"
          "}\n",
    },
    {
        .name = "shared case labels across a sparse switch",
        .argument = 17,
        .expected = INT64_C(17),
        .source =
          "static long pick(unsigned long v)\n"
          "{\n"
          "    switch (v) {\n"
          "    case 21: case 22: case 23: return 1;\n"
          "    case 0x8000000000000000ul: case 0x8000000000000001ul: case 0x8000000000000007ul:\n"
          "    case 0x800000000000000dul: case 0x800000000000002dul: case 0x800000000000003ful: return 2;\n"
          "    case 8000: return 3; }\n"
          "    return 4;\n"
          "}\n"
          "long run(long x) {\n"
          "    for (long i = -2; i <= 130; ++i) {\n"
          "        int bit = i == 0 || i == 1 || i == 7 || i == 13 || i == 45 || i == 63;\n"
          "        if (pick(0x8000000000000000ul + (unsigned long)i) != (bit ? 2 : 4)) return -1;\n"
          "        if (pick((unsigned long)i) != (i >= 21 && i <= 23 ? 1 : 4)) return -2;\n"
          "    }\n"
          "    return pick(8000) == 3 ? x : -3;\n"
          "}\n",
    },
    {
        .name = "dense switch",
        .argument = 6,
        .expected = INT64_C(852116448016),
        .source =
          "static long pick(long v)\n"
          "{\n"
          "    long r;\n"
          "    switch (v)\n"
          "    {\n"
          "        case 0: r = 3; break;\n"
          "        case 1: r = 1; break;\n"
          "        case 2: r = 4; break;\n"
          "        case 3: r = 1; break;\n"
          "        case 4: r = 5; break;\n"
          "        case 5: r = 9; break;\n"
          "        case 6: r = 2; break;\n"
          "        case 7: r = 6; break;\n"
          "        case 8: r = 5; break;\n"
          "        case 9: r = 3; break;\n"
          "        default: r = -1; break;\n"
          "    }\n"
          "    return r;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long r = 0;\n"
          "    for (long i = -2; i < 13; i += 1)\n"
          "    {\n"
          "        r = r * 7 + pick(i) + pick(x);\n"
          "    }\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "nested switches can reuse case values and defaults",
        .argument = 0x100000000L,
        .expected = INT64_C(10312),
        .source =
          "static long pick(long outer, long inner)\n"
          "{\n"
          "    switch (outer)\n"
          "    {\n"
          "        case 0:\n"
          "            switch (inner)\n"
          "            {\n"
          "                case 0: return 1;\n"
          "                case 0x100000000L: return 2;\n"
          "                default: return 3;\n"
          "            }\n"
          "        case 1: case 2: case 3: case 4: return 4;\n"
          "        case 5: case 6: case 7: case 8: return 5;\n"
          "        default: return 10;\n"
          "    }\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    return pick(0, x) + pick(0, 0) * 10 + pick(0, 2) * 100 + pick(10, x) * 1000;\n"
          "}\n",
    },
    {
        .name = "goto",
        .argument = 10,
        .expected = INT64_C(294),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long r = 0;\n"
          "    long i = 0;\n"
          "again:\n"
          "    if (i >= x)\n"
          "    {\n"
          "        goto done;\n"
          "    }\n"
          "    r += i * i;\n"
          "    i += 1;\n"
          "    if (i == 7)\n"
          "    {\n"
          "        goto skip;\n"
          "    }\n"
          "    r += 1;\n"
          "skip:\n"
          "    goto again;\n"
          "done:\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "arrays and pointers",
        .argument = 5,
        .expected = INT64_C(642643),
        .source =
          "long run(long x)\n"
          "{\n"
          "    int a[16];\n"
          "    int* p = a;\n"
          "    for (int i = 0; i < 16; i += 1)\n"
          "    {\n"
          "        *p++ = i * (int)x + 1;\n"
          "    }\n"
          "    int* q = &a[3];\n"
          "    long r = q[2] + *(q - 1) * 3 + (p - q) * 100 + (q < p) * 1000;\n"
          "    q += 4;\n"
          "    r += *q * 7 + q[-2];\n"
          "    char* bytes = (char*)a;\n"
          "    r += bytes[4] + (long)sizeof(a) * 10000;\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "two dimensions",
        .argument = 3,
        .expected = INT64_C(40620),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long m[4][5];\n"
          "    for (long i = 0; i < 4; i += 1)\n"
          "    {\n"
          "        for (long j = 0; j < 5; j += 1)\n"
          "        {\n"
          "            m[i][j] = i * 10 + j + x;\n"
          "        }\n"
          "    }\n"
          "    long (*row)[5] = m + 1;\n"
          "    long r = 0;\n"
          "    for (long j = 0; j < 5; j += 1)\n"
          "    {\n"
          "        r += row[1][j] * (j + 1) + (*row)[j];\n"
          "    }\n"
          "    return r + (long)sizeof(m) + (long)sizeof(*row) * 1000;\n"
          "}\n",
    },
    {
        .name = "structs",
        .argument = 11,
        .expected = INT64_C(331698821),
        .source =
          "typedef struct Point\n"
          "{\n"
          "    int x;\n"
          "    int y;\n"
          "} Point;\n"
          "typedef struct Box\n"
          "{\n"
          "    Point low;\n"
          "    Point high;\n"
          "    char tag;\n"
          "    long weight;\n"
          "} Box;\n"
          "long run(long x)\n"
          "{\n"
          "    Box a = { { 1, 2 }, { (int)x, (int)x * 2 }, 'k', 99 };\n"
          "    Box b = a;\n"
          "    b.low.x += 5;\n"
          "    b.high = a.low;\n"
          "    Box* p = &b;\n"
          "    p->weight -= x;\n"
          "    p->tag += 1;\n"
          "    Point* q = &p->high;\n"
          "    q->y *= 9;\n"
          "    return a.low.x + a.high.y * 10 + b.low.x * 100 + b.high.y * 1000 + b.weight * 10000 + b.tag * 100000 + (long)sizeof(Box) * 10000000;\n"
          "}\n",
    },
    {
        .name = "linked list",
        .argument = 6,
        .expected = INT64_C(131224),
        .source =
          "struct Node\n"
          "{\n"
          "    long value;\n"
          "    struct Node* next;\n"
          "};\n"
          "long run(long x)\n"
          "{\n"
          "    struct Node nodes[8];\n"
          "    struct Node* head = 0;\n"
          "    for (long i = 0; i < 8; i += 1)\n"
          "    {\n"
          "        nodes[i].value = i * x + 1;\n"
          "        nodes[i].next = head;\n"
          "        head = &nodes[i];\n"
          "    }\n"
          "    long r = 0;\n"
          "    for (struct Node* n = head; n; n = n->next)\n"
          "    {\n"
          "        r = r * 3 + n->value;\n"
          "    }\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "union",
        .argument = 305419896,
        .expected = INT64_C(60672),
        .source =
          "union Word\n"
          "{\n"
          "    unsigned int whole;\n"
          "    unsigned short halves[2];\n"
          "    unsigned char bytes[4];\n"
          "};\n"
          "long run(long x)\n"
          "{\n"
          "    union Word w;\n"
          "    w.whole = (unsigned int)x;\n"
          "    long r = w.bytes[0] + w.bytes[3] * 256 + w.halves[1] * 65536l;\n"
          "    w.bytes[1] = 0xff;\n"
          "    return r ^ w.whole;\n"
          "}\n",
    },
    {
        .name = "bit fields",
        .argument = 77,
        .expected = INT64_C(6163609904),
        .source =
          "struct Flags\n"
          "{\n"
          "    unsigned int a : 3;\n"
          "    int b : 5;\n"
          "    unsigned int c : 12;\n"
          "    unsigned int d : 20;\n"
          "    int e : 1;\n"
          "};\n"
          "long run(long x)\n"
          "{\n"
          "    struct Flags f = { 0 };\n"
          "    f.a = (unsigned int)x;\n"
          "    f.b = (int)x;\n"
          "    f.c = (unsigned int)(x * 100);\n"
          "    f.d = (unsigned int)x << 9;\n"
          "    f.e = -1;\n"
          "    f.c += 5;\n"
          "    f.b -= 3;\n"
          "    return f.a + f.b * 10 + f.c * 1000 + (long)(f.d >> 6) * 10000000 + f.e + (long)sizeof(struct Flags) * 100;\n"
          "}\n",
    },
    {
        .name = "enums and sizeof",
        .argument = 2,
        .expected = INT64_C(89538647),
        .source =
          "enum Color\n"
          "{\n"
          "    RED,\n"
          "    GREEN = 5,\n"
          "    BLUE,\n"
          "    WIDE = 1 << 20\n"
          "};\n"
          "long run(long x)\n"
          "{\n"
          "    enum Color c = (enum Color)(x + 4);\n"
          "    long r = RED + GREEN * 10 + BLUE * 100 + (c == BLUE) * 1000 + WIDE;\n"
          "    r += (long)sizeof(char) + (long)sizeof(short) * 10 + (long)sizeof(int) * 100 + (long)sizeof(long) * 1000 + (long)sizeof(void*) * 10000;\n"
          "    r += (long)sizeof(enum Color) * 100000 + (long)_Alignof(long) * 1000000 + (long)sizeof r * 10000000;\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "many arguments",
        .argument = 3,
        .expected = INT64_C(763965),
        .source =
          "static long mix(long a, int b, short c, char d, unsigned e, long f, long g, int h, long i, unsigned char j)\n"
          "{\n"
          "    return a + b * 2 + c * 3 + d * 5 + (long)e * 7 + f * 11 + g * 13 + h * 17 + i * 19 + j * 23;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    return mix(x, (int)x + 1, (short)(x + 2), (char)(x + 3), (unsigned)(x + 4), x + 5, x + 6, (int)x + 7, x + 8, (unsigned char)(x + 9)) + mix(1, 2, 3, 4, 5, 6, 7, 8, 9, 10) * 1000;\n"
          "}\n",
    },
    {
        .name = "recursion",
        .argument = 20,
        .expected = INT64_C(676521),
        .source =
          "static long fib(long n)\n"
          "{\n"
          "    return n < 2 ? n : fib(n - 1) + fib(n - 2);\n"
          "}\n"
          "static long gcd(long a, long b)\n"
          "{\n"
          "    return b == 0 ? a : gcd(b, a % b);\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    return fib(x) * 100 + gcd(x * 21, 1071);\n"
          "}\n",
    },
    {
        .name = "function pointers",
        .argument = 4,
        .expected = INT64_C(9256144),
        .source =
          "static long twice(long v)\n"
          "{\n"
          "    return v * 2;\n"
          "}\n"
          "static long square(long v)\n"
          "{\n"
          "    return v * v;\n"
          "}\n"
          "static long apply(long (*f)(long), long v, int times)\n"
          "{\n"
          "    while (times-- > 0)\n"
          "    {\n"
          "        v = f(v);\n"
          "    }\n"
          "    return v;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long (*table[2])(long) = { twice, square };\n"
          "    long (*f)(long) = x > 3 ? square : twice;\n"
          "    return apply(table[0], x, 5) + apply(table[1], x, 2) * 1000 + f(x) + (*table[1])(3) * 1000000;\n"
          "}\n",
    },
    {
        .name = "records by value",
        .argument = 8,
        .expected = INT64_C(1222801502),
        .source =
          "typedef struct Pair\n"
          "{\n"
          "    long a;\n"
          "    long b;\n"
          "} Pair;\n"
          "typedef struct Big\n"
          "{\n"
          "    long v[5];\n"
          "    int tail;\n"
          "} Big;\n"
          "typedef struct Small\n"
          "{\n"
          "    char c;\n"
          "    short s;\n"
          "} Small;\n"
          "static Pair swap(Pair p)\n"
          "{\n"
          "    Pair r = { p.b, p.a };\n"
          "    return r;\n"
          "}\n"
          "static Big fill(long seed, Small s)\n"
          "{\n"
          "    Big b;\n"
          "    for (int i = 0; i < 5; i += 1)\n"
          "    {\n"
          "        b.v[i] = seed * (i + 1) + s.c;\n"
          "    }\n"
          "    b.tail = s.s;\n"
          "    return b;\n"
          "}\n"
          "static long total(Big b, Pair p, Small s)\n"
          "{\n"
          "    long r = b.tail + p.a * 3 + p.b * 5 + s.c + s.s;\n"
          "    for (int i = 0; i < 5; i += 1)\n"
          "    {\n"
          "        r += b.v[i];\n"
          "    }\n"
          "    return r;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    Pair p = { x, x + 100 };\n"
          "    Small s = { 3, 400 };\n"
          "    Pair q = swap(p);\n"
          "    Big b = fill(x, s);\n"
          "    return total(b, swap(q), s) + q.a * 100000 + total(fill(2, s), q, s) * 1000000;\n"
          "}\n",
    },
    {
        .name = "globals",
        .argument = 13,
        .expected = INT64_C(6361057),
        .source =
          "static int counter = 5;\n"
          "long shared = 1000;\n"
          "static long table[6] = { 1, 1, 2, 3, 5, 8 };\n"
          "static long* cursor = &table[2];\n"
          "static const char letters[] = \"tape\";\n"
          "struct Named\n"
          "{\n"
          "    const char* name;\n"
          "    long* where;\n"
          "    int values[3];\n"
          "};\n"
          "static struct Named named = { \"path\", &shared, { 7, 8 } };\n"
          "static long zeroes[100];\n"
          "long run(long x)\n"
          "{\n"
          "    counter += (int)x;\n"
          "    shared -= counter;\n"
          "    cursor += 2;\n"
          "    zeroes[x] = table[5] + *cursor;\n"
          "    long r = counter + shared * 10 + *cursor * 10000 + zeroes[x] * 100000 + zeroes[0] + letters[1] + (long)sizeof(letters) * 1000000;\n"
          "    r += named.name[2] + *named.where + named.values[1] * 3 + named.values[2];\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "strings",
        .argument = 3,
        .expected = INT64_C(3161626),
        .source =
          "static long length(const char* s)\n"
          "{\n"
          "    long n = 0;\n"
          "    while (s[n])\n"
          "    {\n"
          "        n += 1;\n"
          "    }\n"
          "    return n;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    const char* a = \"one core\" \" and its lanes\";\n"
          "    char b[] = \"window\\n\\t\\x41\\101\\0tail\";\n"
          "    const char* list[] = { \"a\", \"bc\", \"def\" };\n"
          "    long r = length(a) + length(b) * 100 + (long)sizeof(b) * 10000 + length(list[x - 1]) * 1000000;\n"
          "    r += a[4] + b[6] + b[8] + b[9] + \"xyz\"[1] + 'q' + '\\'' + '\\\\';\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "pooled string operands and separate char arrays",
        .argument = 31,
        .expected = INT64_C(582),
        .source =
          "#define FIRST \"abcdefghijklmnopqrstuvwxyz012345\" \"\\0left\"\n"
          "#define OTHER \"abcdefghijklmnopqrstuvwxyz012345\" \"\\0best\"\n"
          "static const char *const before = FIRST;\n"
          "static char writable[] = FIRST;\n"
          "static const char *const other = OTHER;\n"
          "static const char *const again = \"abcdefghijklmnopqrstuvwxyz012345\\0left\";\n"
          "static const char *const empty = \"\";\n"
          "static const char *const tail = &(FIRST)[33];\n"
          "long run(long x)\n"
          "{\n"
          "    char local[] = FIRST;\n"
          "    local[33] = 'L';\n"
          "    writable[34] = 'E';\n"
          "    return before[x] + before[32] + other[33] + again[33] + local[33] + writable[34]\n"
          "        + tail[2] + empty[0] + (long)sizeof(local) + (long)sizeof(writable);\n"
          "}\n",
    },
    {
        .name = "static locals",
        .argument = 5,
        .expected = INT64_C(209368732),
        .source =
          "static long next(void)\n"
          "{\n"
          "    static long state = 7;\n"
          "    state = state * 31 + 3;\n"
          "    return state;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long r = 0;\n"
          "    for (long i = 0; i < x; i += 1)\n"
          "    {\n"
          "        r ^= next();\n"
          "    }\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "compound assignment",
        .argument = 1000,
        .expected = INT64_C(4294948515),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long a = x;\n"
          "    a += 7; a -= 3; a *= 5; a /= 3; a %= 1000; a <<= 4; a >>= 1; a |= 0x101; a &= 0xffff; a ^= 0x0f0f;\n"
          "    unsigned char c = 200;\n"
          "    c += 100;\n"
          "    c <<= 1;\n"
          "    short s = 30000;\n"
          "    s += 10000;\n"
          "    int i = 7;\n"
          "    i *= -3;\n"
          "    i /= 2;\n"
          "    unsigned u = 5;\n"
          "    u -= 10;\n"
          "    u >>= 28;\n"
          "    long* p = &a;\n"
          "    *p += c + s + i + u;\n"
          "    return a;\n"
          "}\n",
    },
    {
        .name = "increments",
        .argument = 4,
        .expected = INT64_C(1024869876),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long a[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };\n"
          "    long* p = a;\n"
          "    long i = x;\n"
          "    long r = i++ + ++i;\n"
          "    r = r * 10 + i-- - --i;\n"
          "    r = r * 10 + *p++ + *++p;\n"
          "    r = r * 10 + (*p)++ + ++*p;\n"
          "    r = r * 10 + p[1]-- + --p[1];\n"
          "    r = r * 10 + a[i++] + a[--i];\n"
          "    char c = 127;\n"
          "    c++;\n"
          "    r = r * 1000 + c;\n"
          "    return r + i;\n"
          "}\n",
    },
    {
        .name = "comma and casts",
        .argument = 9,
        .expected = INT64_C(111790),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long a = (x += 1, x * 2);\n"
          "    long b = 0;\n"
          "    for (long i = 0, j = 10; i < j; i += 1, j -= 1)\n"
          "    {\n"
          "        b += i * j;\n"
          "    }\n"
          "    void* p = &a;\n"
          "    long* q = (long*)p;\n"
          "    unsigned long bits = (unsigned long)q;\n"
          "    long same = (long*)bits == &a;\n"
          "    return a + b * 100 + same * 100000 + (long)(char)300 + (long)(unsigned char)-1 + (long)(short)70000 + (long)(_Bool)x * 7;\n"
          "}\n",
    },
    {
        .name = "wide arithmetic",
        .argument = 987654321,
        .expected = INT64_C(214314898039968744),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long long a = (long long)x * x;\n"
          "    unsigned long long b = (unsigned long long)x * 0xfedcba9876543211ull;\n"
          "    long r = (long)(a / 12345) + (long)(a % 12345) + (long)(b / 1000003) + (long)(b % 1000003);\n"
          "    r += (-a) / 77 + (-a) % 77 + (long)((unsigned long long)-a / 77);\n"
          "    r += (long)(b >> 60) + (long)(a >> 20) + (long)((-a) >> 20);\n"
          "    int small = (int)x;\n"
          "    unsigned usmall = (unsigned)x;\n"
          "    r += small / 7 + small % 7 + (-small) / 7 + (-small) % 7 + (long)(usmall / 7u) + (long)(usmall % 7u);\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "floating point",
        .argument = 7,
        .expected = INT64_C(10018506811),
        .source =
          "static double half(double v)\n"
          "{\n"
          "    return v / 2;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    double d = x * 1.5 + 0.25;\n"
          "    float f = (float)x / 3;\n"
          "    d += half(d) + f;\n"
          "    float g = f * f - 1.0f;\n"
          "    long r = (long)d + (long)(g * 1000) + (long)(d * 1e6);\n"
          "    r += (d > 10.0) + (f < 2.5f) * 2 + (d == d) * 4 + (g != f) * 8;\n"
          "    unsigned u = (unsigned)(d * 3);\n"
          "    int i = (int)-d;\n"
          "    double back = u + i + (double)x;\n"
          "    return r + (long)back * 1000 + (long)(float)1e10 + (long)(0.1 + 0.2 > 0.3);\n"
          "}\n",
    },
    {
        .name = "initializers",
        .argument = 2,
        .expected = INT64_C(1280907),
        .source =
          "struct Item\n"
          "{\n"
          "    int id;\n"
          "    char name[6];\n"
          "    long values[3];\n"
          "};\n"
          "long run(long x)\n"
          "{\n"
          "    int plain[5] = { 1, 2, 3 };\n"
          "    int designated[6] = { [1] = 10, [4] = 40, 50 };\n"
          "    struct Item items[3] = { { 1, \"one\", { 1, 2, 3 } }, { .name = \"two\", .id = 2 }, { 3, { 't', 'h' }, { [2] = 9 } } };\n"
          "    char text[8] = \"abc\";\n"
          "    long r = plain[2] + plain[4] + designated[1] + designated[4] + designated[5] + designated[0];\n"
          "    r = r * 10 + items[1].id + items[1].name[2] + items[2].values[2] + items[0].values[x] + items[2].name[1] + items[2].name[3];\n"
          "    r = r * 10 + text[2] + text[5] + (long)sizeof(items);\n"
          "    int size_from[] = { 1, 2, 3, 4, 5, 6, 7 };\n"
          "    return r * 100 + (long)(sizeof(size_from) / sizeof(size_from[0]));\n"
          "}\n",
    },
    {
        .name = "macros",
        .argument = 6,
        .expected = INT64_C(60260408),
        .source =
          "#define SIX 6\n"
          "#define TWICE(v) ((v) + (v))\n"
          "#define APPLY(f, v) f(v)\n"
          "#define JOIN(a, b) a##b\n"
          "#define TEXT(v) #v\n"
          "#define TEXT_OF(v) TEXT(v)\n"
          "#define SUM(first, ...) sum(first, __VA_ARGS__, 0)\n"
          "#define EMPTY\n"
          "#define NESTED TWICE(SIX) + JOIN(SI, X)\n"
          "static long self = 3;\n"
          "#define self (self + 1)\n"
          "static long sum(long first, long a, long b, long c)\n"
          "{\n"
          "    return first + a * 10 + b * 100 + c * 1000;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long JOIN(va, lue) = TWICE(x) EMPTY;\n"
          "    long r = APPLY(TWICE, value) + NESTED + SUM(1, 2, 3) + self;\n"
          "    r += (long)sizeof(TEXT(a  b   c)) * 10000 + (long)sizeof(TEXT_OF(SIX)) * 100000 + TEXT_OF(TWICE(1))[3];\n"
          "#undef SIX\n"
          "#define SIX 60\n"
          "    return r + SIX * 1000000;\n"
          "}\n",
    },
    {
        // (#3743) An object-like macro met only inside other macros' expansions, as INNER is inside OUTER's (an argument
        // that invokes a macro sends OUTER's uses to the engine): its expansion is kept once the engine is done with a
        // use, copied at the next, and made again after a name it met is defined, undefined, pushed or popped; USES_A
        // and USES_B, kept apart, each go out of date with their own names.
        .name = "macros met inside other macros' expansions, kept and made again",
        .argument = 1,
        .expected = INT64_C(87420956),
        .source =
          "#define X(a) ((a) * 2)\n"
          "#define Y 3\n"
          "#define INNER (X(1) + Y + plain_name)\n"
          "#define OUTER(v) ((v) + INNER)\n"
          "#define LIST X(10) + X(20)\n"
          "#define A 1\n"
          "#define B 10\n"
          "#define USES_A (A + 1)\n"
          "#define USES_B (B + 2)\n"
          "#define CALL_A(v) ((v) * USES_A)\n"
          "#define CALL_B(v) ((v) * USES_B)\n"
          "static long plain_name = 100;\n"
          "long run(long x)\n"
          "{\n"
          "    long s = x;\n"
          "    s = s * 3 + OUTER(X(1));\n"
          "    s = s * 3 + OUTER(X(2));\n"
          "    s = s * 3 + OUTER(2);\n"
          "#undef Y\n"
          "#define Y 5\n"
          "    s = s * 3 + OUTER(X(3));\n"
          "#undef X\n"
          "#define X(a) ((a) + 1)\n"
          "    s = s * 3 + OUTER(X(4)) + (LIST);\n"
          "#define plain_name 7\n"
          "    s = s * 3 + OUTER(X(5));\n"
          "#undef plain_name\n"
          "    s = s * 3 + OUTER(X(6));\n"
          "#pragma push_macro(\"Y\")\n"
          "#undef Y\n"
          "#define Y 11\n"
          "    s = s * 3 + OUTER(X(7));\n"
          "#pragma pop_macro(\"Y\")\n"
          "    s = s * 3 + OUTER(X(8));\n"
          "    s = s * 3 + CALL_A(X(1));\n"
          "#undef A\n"
          "#define A 2\n"
          "    s = s * 3 + CALL_B(X(1));\n"
          "#undef A\n"
          "#define A 3\n"
          "    s = s * 3 + CALL_B(X(2)) + CALL_A(X(2));\n"
          "#undef B\n"
          "#define B 20\n"
          "    s = s * 3 + CALL_B(X(3)) + CALL_A(X(3));\n"
          "    return s;\n"
          "}\n",
    },
    {
        .name = "conditional compilation",
        .argument = 1,
        .expected = INT64_C(5238),
        .source =
          "#define LEVEL 3\n"
          "#if LEVEL > 5\n"
          "#error not this\n"
          "#elif LEVEL == 3 && defined(LEVEL) && !defined(MISSING)\n"
          "#define PICK 30\n"
          "#else\n"
          "#define PICK 1\n"
          "#endif\n"
          "#ifdef MISSING\n"
          "#define SECOND 1\n"
          "#else\n"
          "#ifndef SECOND\n"
          "#define SECOND 200\n"
          "#endif\n"
          "#endif\n"
          "#if 0\n"
          "this text is skipped: it isn't C, \"a literal with /* inside\", '\"', # not a directive\n"
          "#elif (1 << 4) == 16 && 'a' == 97 && (-1 < 0) && (2 > 1 ? 1 : 0)\n"
          "#define THIRD 5000\n"
          "#endif\n"
          "long run(long x)\n"
          "{\n"
          "    return x + PICK + SECOND + THIRD /* a comment */ + 7 // a line comment\n"
          "        ;\n"
          "}\n",
    },
    {
        .name = "types and qualifiers",
        .argument = 12,
        .expected = INT64_C(3318344),
        .source =
          "typedef unsigned long Size;\n"
          "typedef const char* Text;\n"
          "typedef struct Wrapped\n"
          "{\n"
          "    Size count;\n"
          "    volatile int live;\n"
          "} Wrapped;\n"
          "typedef long Row[4];\n"
          "typedef long (*Step)(long);\n"
          "static long plus(long v)\n"
          "{\n"
          "    return v + 1;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    const Size limit = 40;\n"
          "    Wrapped w = { (Size)x, 1 };\n"
          "    Row row = { 1, 2, 3, 4 };\n"
          "    Step step = plus;\n"
          "    Text text = \"qualifiers\";\n"
          "    register int counted = 0;\n"
          "    for (Size i = 0; i < limit && w.live; i += w.count)\n"
          "    {\n"
          "        counted += 1;\n"
          "    }\n"
          "    signed long int a = -3;\n"
          "    unsigned long int b = 3;\n"
          "    long unsigned c = (Size)a + b;\n"
          "    return counted + row[3] * 10 + step(x) * 100 + text[1] * 1000 + (long)c + (long)sizeof(Row) * 100000;\n"
          "}\n",
    },
    {
        .name = "booleans",
        .argument = 256,
        .expected = INT64_C(111101),
        .source =
          "long run(long x)\n"
          "{\n"
          "    _Bool a = x;\n"
          "    _Bool b = x & 0xff;\n"
          "    _Bool c = 1.0;\n"
          "    long* p = &x;\n"
          "    _Bool d = p;\n"
          "    a += 5;\n"
          "    return a + b * 10 + c * 100 + d * 1000 + (long)sizeof(_Bool) * 10000 + (_Bool)(x >> 8) * 100000;\n"
          "}\n",
    },
    {
        .name = "variable arguments",
        .argument = 4,
        .expected = INT64_C(701215),
        .source =
          "typedef __builtin_va_list va_list;\n"
          "static long gather(int count, ...)\n"
          "{\n"
          "    va_list ap;\n"
          "    __builtin_va_start(ap, count);\n"
          "    long r = 0;\n"
          "    for (int i = 0; i < count; i += 1)\n"
          "    {\n"
          "        if (i % 3 == 2)\n"
          "        {\n"
          "            r += (long)(__builtin_va_arg(ap, double) * 10);\n"
          "        }\n"
          "        else if (i % 3 == 1)\n"
          "        {\n"
          "            r += __builtin_va_arg(ap, int) * 3;\n"
          "        }\n"
          "        else\n"
          "        {\n"
          "            r += __builtin_va_arg(ap, long);\n"
          "        }\n"
          "    }\n"
          "    __builtin_va_end(ap);\n"
          "    return r;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    return gather(9, x, 2, 1.5, 100l, 4, 2.5, 1000l, 6, 3.5) + gather(0) + gather(1, 7l) * 100000;\n"
          "}\n",
    },
    {
        .name = "pointer comparisons",
        .argument = 5,
        .expected = INT64_C(34901016),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long a[10];\n"
          "    long* low = &a[1];\n"
          "    long* high = &a[x + 2];\n"
          "    long r = (high - low) + (low < high) * 10 + (high <= low) * 100 + (low != high) * 1000 + (&a[10] - a) * 10000;\n"
          "    char* bytes = (char*)high;\n"
          "    r += (bytes - (char*)low) * 100000;\n"
          "    long* null = 0;\n"
          "    r += (null == 0) * 10000000 + (low && !null) * 20000000;\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "a pointer difference divided under held temporaries",
        .argument = 9,
        .expected = INT64_C(13320959),
        .source =
          "struct V { int a; int b; int c; };\n"
          "static struct V records[100];\n"
          "static long differences(long x1, long y1, long x2, long y2, long x3, long y3, struct V* p, struct V** q, long i, long x4)\n"
          "{\n"
          "    /* Five products held while p - q[i] is divided by 12: the division's evictions moved the first product\n"
          "       into the registers q[i]'s load had used, where the released operand's spill overwrote it. */\n"
          "    return x1 * y1 + (x2 * y2 + (x3 * y3 + (x4 * x4 + (x1 * x2 + (p - q[i])))));\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    struct V* q[4] = { records + 3, records + 17, records + 40, records + 71 };\n"
          "    long r = 0;\n"
          "    for (long k = 0; k < 4; k += 1)\n"
          "    {\n"
          "        r = r * 31 + differences(x, x + 2, x - 3, 5, 7, x + k, records + 90 - k, q, k, x + 1);\n"
          "    }\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "qualified pointer subtraction and a record's aligned typedef",
        .argument = 6,
        .expected = INT64_C(688),
        .source =
          "struct S { long a, b; };\n"
          "typedef struct S A __attribute__((aligned(16)));\n"
          "static struct S pass(A x) { return x; }\n"
          "long run(long n)\n"
          "{\n"
          "    struct S row[2] = { {n, n + 1}, {n * 2, n * 3} };\n"
          "    A x = row[0];\n"
          "    struct S z = pass(x);\n"
          "    long call = z.a + z.b;\n"
          "    const struct S saved = row[1];\n"
          "    z = n ? x : saved;\n"
          "    const struct S* high = &row[1];\n"
          "    struct S* low = row;\n"
          "    void* bytes = low;\n"
          "    void* later = bytes + 2;\n"
          "    unsigned long repr = (unsigned long)bytes;\n"
          "    void* back = (void*)repr;\n"
          "    _Bool present = back;\n"
          "    return z.a * 100 + z.b * 10 + (high - low) + present * 2 + (later - bytes) + call;\n"
          "}\n",
    },
    {
        .name = "negative operands",
        .argument = -37,
        .expected = INT64_C(76389),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long r = x / 5 + x % 5 * 10 + (x >> 2) * 100 + (-x) / 5 * 1000 + (x / -5) * 10000;\n"
          "    int i = (int)x;\n"
          "    r += (i >> 1) + (i / 4) * 3 + (i % 8) * 5 + ((unsigned)i >> 28) * 7 + (i < 0 ? -i : i) * 11;\n"
          "    r += ~x + -(-x) + +x + (x & -x) * 13;\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "a large frame",
        .argument = 100,
        .expected = INT64_C(979702),
        .source =
          "long run(long x)\n"
          "{\n"
          "    int big[5000];\n"
          "    long wide[600];\n"
          "    for (int i = 0; i < 5000; i += 1)\n"
          "    {\n"
          "        big[i] = i * (int)x;\n"
          "    }\n"
          "    for (int i = 0; i < 600; i += 1)\n"
          "    {\n"
          "        wide[i] = big[i * 8] + i;\n"
          "    }\n"
          "    char small = 3;\n"
          "    return wide[599] + big[4999] + small + wide[0];\n"
          "}\n",
    },
    {
        .name = "scopes",
        .argument = 3,
        .expected = INT64_C(75),
        .source =
          "static long x_global = 50;\n"
          "long run(long x)\n"
          "{\n"
          "    long v = x;\n"
          "    {\n"
          "        long v = x * 2;\n"
          "        {\n"
          "            long v = x * 3;\n"
          "            x_global += v;\n"
          "        }\n"
          "        x_global += v;\n"
          "    }\n"
          "    for (int v = 0; v < 2; v += 1)\n"
          "    {\n"
          "        long x_global = 1000;\n"
          "        x_global += v;\n"
          "        v += (int)x_global / 1000;\n"
          "    }\n"
          "    do { long v = 7; x_global += v; } while (0);\n"
          "    return x_global + v;\n"
          "}\n",
    },
    {
        .name = "nested calls",
        .argument = 2,
        .expected = INT64_C(356944),
        .source =
          "static long add3(long a, long b, long c)\n"
          "{\n"
          "    return a + b * 10 + c * 100;\n"
          "}\n"
          "static long id(long v)\n"
          "{\n"
          "    return v;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    return add3(id(x), add3(id(1), id(2), add3(x, x, x)), id(add3(id(id(3)), x ? id(4) : id(5), id(6) + id(7)))) + add3(x++, x++, x++);\n"
          "}\n",
    },
    {
        .name = "character and integer constants",
        .argument = 0,
        .expected = INT64_C(4391248324),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long r = 2l + 'a' + '\\n' + '\\0' + '\\x7f' + '\\177' + L'c' + 0x7fffffff + 017 + 0b101 + 1u + 3ul + 4ll + 5ull;\n"
          "    r += (long)sizeof(1) + (long)sizeof(1l) * 10 + (long)sizeof(4294967296) * 100 + (long)sizeof(2147483648) * 1000 + (long)sizeof(0x80000000) * 10000;\n"
          "    r += (long)sizeof('a') * 100000 + (long)sizeof(1.0) * 1000000 + (long)sizeof(1.0f) * 10000000;\n"
          "    r += (-2147483647 - 1 < 0) + (0x80000000 > 0) * 2 + (18446744073709551615ull == -1ul) * 4;\n"
          "    r += (long)0Xf + 0xA9 + 0XaBc + 0xdE0F + 0xB00B5 + 0XaBcDeF + 0x7654321 + 0X7ABCdeF0;\n"
          "    r += (0xFFFFFFFF >> 31) + (0x80u >> 4) + (long)0x1.Ap4;\n"
          "    return r + x;\n"
          "}\n",
    },
    {
        .name = "byte array initializers across tape windows",
        .argument = 0,
        .expected = INT64_C(113520),
        .source =
          "#define ROW 0,1,15,16,31,32,63,64,127,128,129,160,192,224,254,255\n"
          "static const unsigned char bytes[] = { ROW, ROW, [35] = (1u << 7), 7 };\n"
          "static const signed char signs[18] = { 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,127,-1,3 };\n"
          "long run(long x)\n"
          "{\n"
          "    long sum = x + (long)sizeof(bytes) * 1000 + (long)sizeof(signs);\n"
          "    for (unsigned i = 0; i < sizeof(bytes); ++i) sum += (long)(i + 1) * bytes[i];\n"
          "    for (unsigned i = 0; i < sizeof(signs); ++i) sum += (long)(i + 1) * signs[i];\n"
          "    return sum;\n"
          "}\n",
    },
    {
        .name = "integer array runs across row boundaries, designators and scalar tails",
        .argument = 0,
        .expected = INT64_C(77318486653),
        .source =
          "#define ROW 0,1,2,3,4,5,6,7,128,255,256,512,1024,4096,16000,32767,\n"
          "static const unsigned short u[][18] = { { ROW 65535, 7 }, 13, ROW 9 };\n"
          "static const short s[] = { -3, ROW 1 + 6, [22] = 9 };\n"
          "static const int i[] = { 2147483647, ROW -2 };\n"
          "static const unsigned int j[] = { ROW 2147483647 };\n"
          "static const long l[] = { 2147483647, ROW -3 };\n"
          "static const unsigned long w[] = { ROW 2147483647 };\n"
          "long run(long x)\n"
          "{\n"
          "    for (unsigned k = 0; k < 18; ++k) x += (long)(k + 1) * (u[0][k] + 3 * u[1][k]);\n"
          "    for (unsigned k = 0; k < 23; ++k) x += (long)(k + 1) * s[k];\n"
          "    for (unsigned k = 0; k < 17; ++k) x += (long)(k + 1) * (i[k] + (long)j[k] + l[k] + (long)w[k]);\n"
          "    return x + i[17] + l[17] + (long)sizeof(u);\n"
          "}\n",
    },
    {
        .name = "a kept expansion and a later definition",
        .argument = 3,
        .expected = INT64_C(1007324),
        .source =
          "#define PASTE(a) a ## x\n"
          "#define THROUGH(a) PASTE(a)\n"
          "#define KEPT THROUGH(N)\n"
          "#define LEVEL 1\n"
          "#define SAVE _Pragma(\"push_macro(\\\"LEVEL\\\")\")\n"
          "long run(long x)\n"
          "{\n"
          "    long Nx = 5;\n"
          "    long qx = 7;\n"
          "    long r = KEPT + KEPT;\n"
          "#define N q\n"
          "    r = r * 100 + KEPT;\n"
          "    SAVE\n"
          "#undef LEVEL\n"
          "#define LEVEL 2\n"
          "    SAVE\n"
          "#undef LEVEL\n"
          "#define LEVEL 3\n"
          "    r = r * 10 + LEVEL;\n"
          "#pragma pop_macro(\"LEVEL\")\n"
          "    r = r * 10 + LEVEL;\n"
          "#pragma pop_macro(\"LEVEL\")\n"
          "    r = r * 10 + LEVEL;\n"
          "    return r + x;\n"
          "}\n",
    },
    {
        .name = "plans for nested macros",
        .argument = 5,
        .expected = INT64_C(3284822),
        .source =
          "static long INNER(long v)\n"
          "{\n"
          "    return v + 1000;\n"
          "}\n"
          "#define CAT(a, b) a ## b\n"
          "#define XCAT(a, b) CAT(a, b)\n"
          "#define TWO(p, q, r) XCAT(XCAT(p, q), r)\n"
          "#define PREC(name, r) CAT(name, r)\n"
          "#define DECL_1(type, function, suffix, args) static type PREC(function, suffix) args\n"
          "#define DECL(type, function, suffix, args) DECL_1(type, function, suffix, args); DECL_1(type, CAT(__, function), suffix, args)\n"
          "#define CALL(function, suffix, args) DECL(REAL, function, suffix, args)\n"
          "#define REAL long\n"
          "CALL(up,, (REAL v));\n"
          "CALL(up, f, (REAL v));\n"
          "#undef REAL\n"
          "#define REAL int\n"
          "CALL(down, l, (REAL v, REAL w));\n"
          "static long up(long v) { return v + 1; }\n"
          "static long __up(long v) { return v + 2; }\n"
          "static long upf(long v) { return v + 3; }\n"
          "static long __upf(long v) { return v + 4; }\n"
          "static int downl(int v, int w) { return v - w; }\n"
          "static int __downl(int v, int w) { return v - 2 * w; }\n"
          "#define G(p) INNER(p)\n"
          "#define INNER(p) CAT(OB, p)\n"
          "#define OB1 INNER(1) * 3\n"
          "#define OB2 7\n"
          "#define ab 7 + v\n"
          "#define PAIR 4, 5\n"
          "#define mn 2, 3\n"
          "#define VAR(x, ...) ((x) * 10 + (__VA_ARGS__ + 0))\n"
          "#define ONE(p) VAR(p)\n"
          "#define ID2(q) VAR(q)\n"
          "#define CATV2(p) ID2(m ## p)\n"
          "#define EMPTY\n"
          "#define H2(a) a ## x\n"
          "#define G2(a) H2(a)\n"
          "#define FN(p) (G2(EMPTY N) + G2(M) + G2(p))\n"
          "#define PICK(a, b, c, ...) c\n"
          "#define V(...) PICK(__VA_ARGS__, two, one, zero)\n"
          "#define ID(x) ((x) + 5)\n"
          "#define APPLY(f, args) f args\n"
          "#define LATER(args) ID args\n"
          "#define DIRECT(p, q) #p q\n"
          "#define WRAP1(p) (p)\n"
          "#define WRAP2(p, q) (WRAP1(p) * 100 + WRAP1(q))\n"
          "enum { zero, one, two };\n"
          "long run(long x)\n"
          "{\n"
          "    long vc = 100;\n"
          "    long Nx = 1, qx = 2, Mx = 10, rx = 20, kx = 100, sx = 200;\n"
          "    unsigned long r = (unsigned long)(up(x) + __up(x) * 10 + upf(x) * 100 + __upf(x) * 1000 + downl(9, 2) * 10000 + __downl(9, 2) * 100000);\n"
          "    r = r * 31 + TWO(a, b, c) + TWO(v, , c) + TWO(v, c + v, c) + G(1) + G(2) + G(1);\n"
          "    r = r * 31 + ONE(PAIR) + ONE(PAIR) + CATV2(n) + CATV2(n);\n"
          "    r = r * 31 + FN(k);\n"
          "#define N q\n"
          "    r = r * 31 + FN(k);\n"
          "#define M r\n"
          "    r = r * 31 + FN(k);\n"
          "#define k s\n"
          "    r = r * 31 + FN(k);\n"
          "    r = r * 31 + V(a) * 10 + V(a, b);\n"
          "    r = r * 31 + APPLY(ID, (1)) + APPLY(ID, (1)) + LATER((2)) + LATER((2));\n"
          "    r = r * 31 + (long)sizeof(DIRECT(x  y, )) + (long)sizeof(DIRECT(x  y, ));\n"
          "    r = r * 31 + WRAP2(__COUNTER__, __COUNTER__) + WRAP2(__COUNTER__, __COUNTER__) + WRAP1(__COUNTER__);\n"
          "    return (long)(r % 1000000007ul);\n"
          "}\n",
    },
    {
        // (#3743) Invocations the engine reads whole inside X-macro lists, written from their macros' plans: pastes into
        // an enum and a switch; # through two levels (XSTR, STR), of an argument with odd spacing, of a string, of an
        // empty one; a paste that makes a macro's name (pre_e1), and an argument that is one (ONE), each the engine's;
        // variable arguments unused, and read by an invocation (no plan); X naming its own list, REGS(ZERO), painted
        // inside it and expanded where X is used outside it; a body that uses no parameter (its kept expansion); and an
        // object-like list of 63 tokens used twice in an epoch, expanded by the engine and then kept. clang 23.1 gives
        // 34427081183999 at -O0 and at -O2 with -fwrapv, and under its undefined-behaviour sanitizer.
        .name = "X-macro lists the engine reads with plans",
        .argument = 3,
        .expected = INT64_C(34427081183999),
        .source =
          "static long REGS(long z) { return z + 1000; }\n"
          "static long ZERO = 5;\n"
          "static long OLIST = 3;\n"
          "static long pre_ax = 1, pre_bx = 2, pre_cx = 3, pre_dx = 5;\n"
          "#define STR(x) #x\n"
          "#define XSTR(x) STR(x)\n"
          "#define CAT(a, b) a ## b\n"
          "#define FIRST(a, ...) a\n"
          "#define ONE 1\n"
          "#define pre_e1 101\n"
          "#define ZERO(n, c, s) + 0\n"
          "#define REGS(X) \\\n"
          "  X(ax, 1, 2) \\\n"
          "  X(bx, 2, 4) \\\n"
          "  X(cx, 3, 8) \\\n"
          "  X(e1, 4, 1) \\\n"
          "  X(dx, 5, 2)\n"
          "#define ODD(X) \\\n"
          "  X(  a   +  b , 6, 1) \\\n"
          "  X(\"q\\\"x\", 7, 1) \\\n"
          "  X(, 8, 1) \\\n"
          "  X(ONE, 9, 1) \\\n"
          "  X(z, 10, 1)\n"
          "#define RESTS(X) \\\n"
          "  X(ax, 11, 1, 2, 3) \\\n"
          "  X(bx, 12) \\\n"
          "  X(cx, 13, 4) \\\n"
          "  X(dx, 14, 5, 6)\n"
          "#define OLIST X(ax, 1, 2) X(bx, 2, 4) X(cx, 3, 8) X(e1, 4, 1) X(dx, 5, 2) X(ax, 6, 1) X(bx, 7, 1)\n"
          "#define X(n, c, s) case (c): return (long)sizeof(XSTR(n)) * 100 + STR(n)[0] + s;\n"
          "static long reg_info(long v)\n"
          "{\n"
          "    switch (v)\n"
          "    {\n"
          "        REGS(X)\n"
          "    }\n"
          "    return 0;\n"
          "}\n"
          "#undef X\n"
          "long run(long x)\n"
          "{\n"
          "    long r = x;\n"
          "#define X(n, c, s) R_ ## n = (c),\n"
          "    enum { REGS(X) R_count };\n"
          "#undef X\n"
          "    r = r * 7 + R_ax + R_bx * 2 + R_e1 * 3 + R_count;\n"
          "    r = r * 1000 + reg_info(1) + reg_info(4) * 2 + reg_info(x % 6);\n"
          "#define X(n, c, s) \"<\" #n \">\",\n"
          "    static const char* const odd[] = { ODD(X) 0 };\n"
          "#undef X\n"
          "    for (int i = 0; odd[i] != 0; i += 1)\n"
          "    {\n"
          "        long h = 0;\n"
          "        for (const char* p = odd[i]; *p != 0; p += 1)\n"
          "        {\n"
          "            h = h * 31 + *p;\n"
          "        }\n"
          "        r = r * 3 + (h & 0xffff);\n"
          "    }\n"
          "#define X(n, c, s) + pre_ ## n\n"
          "    r = r * 5 + (0 REGS(X));\n"
          "#undef X\n"
          "#define X(n, c, ...) + (c)\n"
          "    r = r * 5 + (0 RESTS(X));\n"
          "#undef X\n"
          "#define X(n, c, ...) + FIRST(__VA_ARGS__ + 0, 0)\n"
          "    r = r * 5 + (0 RESTS(X));\n"
          "#undef X\n"
          "#define X(n, c, s) + (c) + REGS(ZERO)\n"
          "    r = r * 5 + (0 REGS(X));\n"
          "    r = r * 5 + (0 X(zz, 9, 9));\n"
          "#undef X\n"
          "#define X(n, c, s) + (c) * OLIST\n"
          "    r = r * 5 + (0 OLIST);\n"
          "    r = r * 5 + (0 OLIST);\n"
          "#undef X\n"
          "#define X(n, c, s) + 1000\n"
          "    r = r * 5 + (0 REGS(X));\n"
          "#undef X\n"
          "#define X(n, c, s) + (long)sizeof(#n) * c\n"
          "    r = r * 5 + (0 ODD(X));\n"
          "#undef X\n"
          "    return r;\n"
          "}\n",
    },
    {
        // The white space of a macro's expansion, which a # of it spells (through a second macro): a body's tokens
        // copied as runs (#3743) keep the white space an empty argument before them left, and an argument's first token
        // the white space its parameter had in the body; around ## operands, empty arguments at either end and in the
        // middle. clang 23.1 gives 779035812 at -O0 and at -O2 with -fwrapv, and under its undefined-behaviour sanitizer.
        .name = "the white space of expansions a # spells",
        .argument = 5,
        .expected = INT64_C(779035812),
        .source =
          "#define STR(x) #x\n"
          "#define XSTR(x) STR(x)\n"
          "#define F2(a, b) [a b]\n"
          "#define F3(a, b, c) <a b c>\n"
          "#define G(a) (a)x y\n"
          "#define H(a, b) a##b c d\n"
          "#define K(a, b) a b##c d\n"
          "#define SP(a) { a }\n"
          "#define NSP(a) {a}\n"
          "#define TAIL(a, b) a+b\n"
          "#define E\n"
          "static const char* const strings[] = {\n"
          "    XSTR(F2(1, )),\n"
          "    XSTR(F2(, 2)),\n"
          "    XSTR(F2(,)),\n"
          "    XSTR(F3(1, , 3)),\n"
          "    XSTR(F3( , , )),\n"
          "    XSTR(F3(1,2,3)),\n"
          "    XSTR(G()),\n"
          "    XSTR(G( )),\n"
          "    XSTR(G(1)),\n"
          "    XSTR(SP(x)),\n"
          "    XSTR(NSP(x)),\n"
          "    XSTR(SP( x )),\n"
          "    XSTR(NSP(  x  )),\n"
          "    XSTR(H(p, q)),\n"
          "    XSTR(H(, q)),\n"
          "    XSTR(H(p, )),\n"
          "    XSTR(K(p, q)),\n"
          "    XSTR(K(, )),\n"
          "    XSTR(F2(E, E)),\n"
          "    XSTR(F2(E 1, 2 E)),\n"
          "    XSTR(TAIL(1, )),\n"
          "    XSTR(TAIL(, 2)),\n"
          "    XSTR(TAIL( 1 , 2 )),\n"
          "};\n"
          "long run(long x)\n"
          "{\n"
          "    unsigned long h = (unsigned long)x;\n"
          "    for (unsigned i = 0; i < sizeof(strings) / sizeof(strings[0]); i += 1)\n"
          "    {\n"
          "        for (const char* p = strings[i]; *p != 0; p += 1)\n"
          "        {\n"
          "            h = h * 131u + (unsigned char)*p;\n"
          "        }\n"
          "        h = h * 7u + i;\n"
          "    }\n"
          "    return (long)(h % 1000000007u);\n"
          "}\n",
    },
    {
        // A ## with a placemarker operand (#4350): `u(6,)x` and `u(,6)x` keep the white space of their left operand, and a
        // placemarker on the right takes none, where tape gave the next token a space; `[x ## y]` and `[x ##y]` with x
        // empty are `[y]`, `[ x ##y]` is `[ y]`, and the right operand's own white space is not the result's. The C
        // standard's t(x, y, z) example (C23 6.10.5.4) gives { 123, 45, 67, 89, 10, 11, 12, } and t(,,) an empty string.
        // clang 23.1 gives 800466749 at -O0 and at -O2 with -fwrapv, and under its undefined-behaviour sanitizer.
        .name = "white space around ## operands with placemarkers (#4350)",
        .argument = 5,
        .expected = INT64_C(800466749),
        .source =
          "#define STR(x) #x\n"
          "#define XSTR(x) STR(x)\n"
          "#define u(a, b) a ## b\n"
          "#define w(x) [x ## y]\n"
          "#define v(x, z) [x ## z]\n"
          "#define w2(x) [x## y]\n"
          "#define w3(x) [x ##y]\n"
          "#define w4(x) [ x ##y]\n"
          "#define t(x, y, z) x ## y ## z\n"
          "static const char* const strings[] = {\n"
          "    XSTR(u(6,)x),\n"
          "    XSTR(u(,6)x),\n"
          "    XSTR(a u(,6)x),\n"
          "    XSTR(w()),\n"
          "    XSTR(v(, b)),\n"
          "    XSTR(w2()),\n"
          "    XSTR(w3()),\n"
          "    XSTR(w4()),\n"
          "    XSTR(t(1,2,3)),\n"
          "    XSTR(t(,4,5)),\n"
          "    XSTR(t(6,,7)),\n"
          "    XSTR(t(8,9,)),\n"
          "    XSTR(t(10,,)),\n"
          "    XSTR(t(,11,)),\n"
          "    XSTR(t(,,12)),\n"
          "    XSTR(t(,,)),\n"
          "};\n"
          "long run(long x)\n"
          "{\n"
          "    unsigned long h = (unsigned long)x;\n"
          "    for (unsigned i = 0; i < sizeof(strings) / sizeof(strings[0]); i += 1)\n"
          "    {\n"
          "        for (const char* p = strings[i]; *p != 0; p += 1)\n"
          "        {\n"
          "            h = h * 131u + (unsigned char)*p;\n"
          "        }\n"
          "        h = h * 7u + i;\n"
          "    }\n"
          "    return (long)(h % 1000000007u);\n"
          "}\n"
    },
    {
        // X-macro lists the engine reads (#3743, front_engine_plan and front_plan_use_list): entries of names and
        // numbers, an argument in parentheses, more than 16 tokens, a variadic X; an argument that is a macro's name
        // (the engine's); names of 62, 63 and 64 bytes pasted (front_paste_names takes those of 63 or fewer); pastes
        // that make keywords and pastes of them (`in ## t`); an entry a `)` follows (a list in parentheses, whose X
        // has tokens after its last parameter, so that a `)` taken into the argument shows); and an X of no
        // parameters. clang 23.1 gives -167894978 at -O0 and at -O2 with -fwrapv, and under its undefined-behaviour
        // sanitizer.
        .name = "X-macro lists the engine reads, and names pasted",
        .argument = 5,
        .expected = INT64_C(-167894978),
        .source =
          "#define ONE 1\n"
          "#define REGS(X) X(AL, 1, 8) X(CL, 2, 8) X(DL, 3, 8) X(BL, 4, 8) X(AX, 5, 16) X(CX, 6, 16) X(EAX, 7, 32) X(RAX, 8, 64) \\\n"
          "    X(NEST, (9), 8) X(SUM, 5 + 5, 8) X(BIG, 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1, 8) X(MAC, ONE + 11, 8) \\\n"
          "    X(Nxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx, 13, 1) X(Nyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyy, 14, 2) X(Nzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz, 15, 4) X(LAST, 16, 128)\n"
          "enum E\n"
          "{\n"
          "#define X(N, C, B) E_##N = C,\n"
          "    REGS(X)\n"
          "#undef X\n"
          "};\n"
          "static long bits(int r)\n"
          "{\n"
          "    switch (r)\n"
          "    {\n"
          "#define X(N, C, B) case E_##N: return B;\n"
          "        REGS(X)\n"
          "#undef X\n"
          "    }\n"
          "    return 0;\n"
          "}\n"
          "#define CAT(a, b) a##b\n"
          "#define TYPES(X) X(in, t) X(lo, ng) X(sh, ort) X(ch, ar) X(dou, ble)\n"
          "#define X(a, b) static CAT(a, b) v_##a##b##_##a = sizeof(CAT(a, b));\n"
          "TYPES(X)\n"
          "#undef X\n"
          "#define VLIST(X) X(1, 2, 3) X(4, 5) X(6) X(7, 8)\n"
          "#define X(first, ...) + first\n"
          "static long vsum = 0 VLIST(X);\n"
          "#undef X\n"
          "#define PAREN(X) (X(1, 2) + X(3, 4))\n"
          "#define X(a, b) ((a) - (b) * 10)\n"
          "static long paren = PAREN(X) + PAREN(X) + PAREN(X);\n"
          "#undef X\n"
          "#define ZLIST(X) X() X() X() X()\n"
          "#define X() + 1\n"
          "static long zsum = 0 ZLIST(X);\n"
          "#undef X\n"
          "long run(long v)\n"
          "{\n"
          "    return bits(E_RAX) * 1000 + bits(E_SUM) + bits(E_Nzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz) + bits(E_Nyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyy) + bits(E_Nxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx) + E_NEST * 100 + E_BIG + E_MAC + E_LAST\n"
          "           + v_int_in + v_long_lo + v_short_sh + v_char_ch * 7 + v_double_dou * 3 + vsum + zsum * 10000 + paren * 1000000 + v;\n"
          "}\n",
    },
    {
        // A plan's uses in the text, as front_expand_fast takes them (#3743): simple invocations, whole in a block of 64
        // raw kinds with no parenthesis before their `)` (their arguments read from masks), with one marker, two in
        // order and out of order, one used twice, none, and an empty argument; runs, plans' stretches and arguments of
        // 15, 16, 17 and more tokens, on both sides of a copy's one store; invocations a parenthesis inside, an argument
        // that is a macro's name, an argument with an invocation (the engine's), more than 64 tokens and variable
        // arguments (the general scan). clang 23.1 gives 1267242705745349 at -O0 and at -O2 with -fwrapv, and under
        // its undefined-behaviour sanitizer.
        .name = "a plan's uses in the text, simple and not",
        .argument = 3,
        .expected = INT64_C(1267242705745349),
        .source =
          "#define NM(x) , x\n"
          "#define NM2(x, y) , x, y\n"
          "#define ROW(a, b) { a, b }\n"
          "#define TWO(a, b) ((a) * 3 + (b))\n"
          "#define SWAP(a, b) ((b) * 5 - (a))\n"
          "#define TWICE(a) ((a) + (a))\n"
          "#define SUMS(a, b, c) ((a) + (b) + (c) + (a))\n"
          "#define LONGP(a, b) ((a) + 1 + 2 + 3 + 4 + 5 + 6 + 7 + 8 + 9 + 10 + 11 + 12 + 13 + 14 + 15 + 16 + 17 + (b) * 2)\n"
          "#define NONE() 7\n"
          "#define LOOSE(a) (0 + a + 0)\n"
          "#define V(a, ...) ((a) + 100)\n"
          "#define P15(a) ((a) + 1 + 2 + 3 + 4 + 5 + 6 + (a))\n"
          "#define P16(a) ((a) + 1 + 2 + 3 + 4 + 5 + 6 + -(a))\n"
          "#define P17(a) ((a) + 1 + 2 + 3 + 4 + 5 + 6 + 7 + (a))\n"
          "#define ONE 1\n"
          "#define SQ(x) ((x) * (x))\n"
          "#define ID(x) x\n"
          "static long max2(long a, long b) { return a > b ? a : b; }\n"
          "static const long T[][8] = {\n"
          "  { 1 NM(2) NM(3) NM(0x4) NM(ONE) NM(SQ(2)) NM2(5, 6) },\n"
          "  { 9 NM((7)) NM(8 + 1) NM(ID(10)) NM2((11), 12) NM( 13 ) NM(14) },\n"
          "  ROW(15, 16), ROW((17), ONE), ROW(SQ(3), 18),\n"
          "};\n"
          "long run(long x)\n"
          "{\n"
          "    long s = 0;\n"
          "    for (int i = 0; i < 2; i += 1)\n"
          "    {\n"
          "        for (int j = 0; j < 8; j += 1)\n"
          "        {\n"
          "            s = s * 3 + T[i][j];\n"
          "        }\n"
          "    }\n"
          "    s += T[2][0] + T[2][1] * 7 + T[3][0] * 11 + T[3][1] * 13 + T[4][0] * 17 + T[4][1];\n"
          "    s = s * 7 + TWO(x, 1) + TWO(max2(x, 2), (3)) + SWAP(x, 9) + SWAP(1, x) + TWICE(x + 1) + TWICE((x));\n"
          "    s = s * 7 + SUMS(1, 2, 3) + SUMS(x, x + 1, x + 2);\n"
          "    s = s * 7 + LONGP(x, 3) + LONGP(1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1, x);\n"
          "    s = s * 7 + NONE() + LOOSE() + LOOSE(x) + LOOSE(+ 4);\n"
          "    s = s * 7 + TWO(1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1, 2) + SWAP(1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1, ID(x));\n"
          "    s = s * 7 + V(x) + V(x, 1) + V(2, x, x + 1, ONE);\n"
          "    s = s * 7 + 1 + 2 + 3 + 4 + 5 + 6 + 7 + 8 + 9 + 10 + 11 + 12 + 13 + 14 + 15 + 16 + 17 + 18 + 19 + 20 + TWO(x, x);\n"
          "    s = s * 7 + P15(x) + P16(x) + P17(x) + TWICE(1 + 1 + 1 + 1 + 1 + 1 + 1 + 1) + TWICE(1 + 1 + 1 + 1 + 1 + 1 + 1 + -1) + TWICE(1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + x);\n"
          "    s = s * 7 + TWO(x, 1) + 1 + 2 + 3 + 4 + 5 + 6 + 7 + -8 + TWO(x, 2) + 1 + 2 + 3 + 4 + 5 + 6 + 7 + 8 + TWO(x, 3) - 1 - 2 - 3 - 4 - 5 - 6 - 7 + TWO(x, 4);\n"
          "    return s;\n"
          "}\n",
    },
    {
        .name = "a conditional whose second arm wants the first arm's register",
        .argument = 5,
        .expected = INT64_C(711910521),
        .source =
          "static long twice(long v) { return v * 2; }\n"
          "long run(long x)\n"
          "{\n"
          "    long r = 0;\n"
          "    for (long n = x; n < x + 12; n += 1)\n"
          "    {\n"
          "        /* Second arms that divide, where the first arm's value is in rax; none of them calls. */\n"
          "        r += n > 6 ? (n - 4) / 2 : (n - 1) / 3;\n"
          "        r += n > 7 ? (n + 5) / 2 : (n + 2) / 3;\n"
          "        r += n > 8 ? (n * 3) / 2 : (n * 7) / 3;\n"
          "        r += n > 9 ? (n - 4) % 5 : (n + 11) % 3;\n"
          "        r += n > 10 ? n + 1 : (n + 40) / 7;\n"
          "        r += n > 11 ? n - 1 : (n + 41) % 7;\n"
          "        r += n > 12 ? n * 2 : (n + 42) / (n + 1);\n"
          "        r += n > 13 ? n * 3 : (n + 43) % (n + 2);\n"
          "        r += n > 14 ? n * 4 : (n + 44) / 5;\n"
          "        r += n > 6 ? (n - 4) / 2 : (n - 1) / 3;\n"
          "        r += n > 7 ? (n + 5) / 2 : (n + 2) / 3;\n"
          "        /* A value under the conditional, a shift's count, calls in either arm, a nested one, floating arms. */\n"
          "        r += (n + 1) * (n > 8 ? n % 7 : n << 2);\n"
          "        r += (n + 2) * (n > 9 ? n : (n << (n & 3)) / 3);\n"
          "        r += n > 10 ? n : twice(n) + 1;\n"
          "        r += n > 11 ? twice(n) : n / 5;\n"
          "        r += n > 12 ? 2 : (n > 8 ? n / 7 : (n + 60) / 9);\n"
          "        double d = n > 9 ? (double)n * 1.5 : (double)n / 4;\n"
          "        float f = n > 10 ? (float)n : (float)(n / 3);\n"
          "        r += (long)(d * 8) + (long)f;\n"
          "        r = r * 31 + (n > 13 ? r % 11 : r / (n + 3));\n"
          "    }\n"
          "    return r % 1000000007l;\n"
          "}\n",
    },
    {
        .name = "skipped groups with long stretches before their directives",
        .argument = 1000,
        .expected = INT64_C(511000),
        .source =
          "#if 0\n"
          "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n"
          "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\n"
          "#else\n"
          "#define A 1\n"
          "#endif\n"
          "#if 0\n"
          "/* a comment that the stretch opens cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc\n"
          "** dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd\n"
          "#else\n"
          "#define B 100\n"
          "*/\n"
          "#else\n"
          "#define B 2\n"
          "#endif\n"
          "#if 0\n"
          "/* a comment that ends eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee */\n"
          "text text text text text text text text text text text text text text text text\n"
          "\"a /* in a string\" ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff\n"
          "// a /* in a line comment gggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggg\n"
          "#else\n"
          "#define C 4\n"
          "#endif\n"
          "#if 0\n"
          "/*\n"
          "** a comment of several lines hhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhh\n"
          "** iiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiii\n"
          "*/\n"
          "#else\n"
          "#define D 8\n"
          "#endif\n"
          "#if 0\n"
          "/*/ a comment that three bytes open jjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjj\n"
          "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk\n"
          "#else\n"
          "#define E 1000\n"
          "*/\n"
          "#else\n"
          "#define E 16\n"
          "#endif\n"
          "#if 0\n"
          "don't stop at this quote llllllllllllllllllllllllllllllllllllllllllllllllllllllllllllllllllllll\n"
          "'/*' mmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmm\n"
          "#else\n"
          "#define G 32\n"
          "#endif\n"
          "#if 0\n"
          "nnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnn /* a comment and */ /* another */\n"
          "/* one */ #else\n"
          "#define H 64\n"
          "#endif\n"
          "#if 0\n"
          "oooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooo\n"
          "pppppppppppppppppppppppppppppppppppppppppppppppppppppppppppppppppppppp \"INTEGER\" % : x # y\n"
          "  #  else\n"
          "#define I 128\n"
          "#endif\n"
          "#if 0\n"
          "/* a comment that is open before the stretch\n"
          "# with a mark in the scan's first block\n"
          "qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqq\n"
          "rrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrr\n"
          "#else\n"
          "#define J 512000\n"
          "*/\n"
          "#else\n"
          "#define J 256\n"
          "#endif\n"
          "long run(long x)\n"
          "{\n"
          "    return x * (A + B + C + D + E + G + H + I + J);\n"
          "}\n",
    },
    {
        .name = "unaligned vector members at three widths with a global and an indexed local",
        .argument = 1,
        .expected = 149,
        .source =
          "typedef unsigned long long V __attribute__((vector_size(64), aligned(1)));\n"
          "typedef unsigned long long H __attribute__((vector_size(32), aligned(1)));\n"
          "typedef unsigned long long Q __attribute__((vector_size(16), aligned(1)));\n"
          "static V seed;\n"
          "struct __attribute__((packed)) Box { unsigned char prefix[65]; V v; H h; Q q; };\n"
          "static unsigned long long mix(struct Box *p, unsigned i)\n"
          "{\n"
          "    V v = p[i].v ^ seed;\n"
          "    H h = p[i].h + p[0].h;\n"
          "    Q q = p[i].q ^ p[0].q;\n"
          "    return v[i] + h[i] + q[i];\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    struct Box b[2];\n"
          "    for (unsigned i=0; i<8; ++i) {\n"
          "        seed[i]=100+i; b[1].v[i]=37*i+3;\n"
          "        if (i<4) { b[0].h[i]=7*i+1; b[1].h[i]=11*i+9; }\n"
          "        if (i<2) { b[0].q[i]=23*i+5; b[1].q[i]=31*i+17; }\n"
          "    }\n"
          "    return (long)mix(b,(unsigned)x);\n"
          "}\n",
    },
    {
        .name = "shufflevector's -1 don't-care lanes and an unsigned selector, four-lane and generic (#4298)",
        .argument = 7,
        .expected = 98,
        .source_path = "tests/tape/shufflevector/dont-care.c",
    },
    {
        .name = "vectors: GNU vector operators, casts, elements, shufflevector and ia32 builtins of 16, 32 and 64 bytes, through nodebug functions set aside",
        .argument = 7,
        .expected = INT64_C(480750046790),
        .source =
          "typedef long long v2di __attribute__((__vector_size__(16), __aligned__(16)));\n"
          "typedef int v4si __attribute__((__vector_size__(16)));\n"
          "typedef unsigned int v4su __attribute__((__vector_size__(16)));\n"
          "typedef char v16qi __attribute__((__vector_size__(16)));\n"
          "typedef signed char v16qs __attribute__((__vector_size__(16)));\n"
          "typedef unsigned char v16qu __attribute__((__vector_size__(16)));\n"
          "typedef long long v4di __attribute__((__vector_size__(32), __aligned__(32)));\n"
          "typedef char v32qi __attribute__((__vector_size__(32)));\n"
          "typedef long long v8di __attribute__((__vector_size__(64), __aligned__(64)));\n"
          "typedef char v64qi __attribute__((__vector_size__(64)));\n"
          "static inline v2di __attribute__((__always_inline__, __nodebug__)) set4(int a, int b, int c, int d) { return (v2di)(v4si){ a, b, c, d }; }\n"
          "static inline v2di __attribute__((__always_inline__, __nodebug__)) add32(v2di a, v2di b) { return (v2di)((v4su)a + (v4su)b); }\n"
          "static inline int __attribute__((__always_inline__, __nodebug__)) unused_one(v2di a) { return __builtin_ia32_pmovmskb128((v16qi)a) + 1; }\n"
          "static inline v4di __attribute__((__always_inline__, __nodebug__)) widen(v2di lo, v2di hi) { return __builtin_shufflevector(lo, hi, 0, 1, 2, 3); }\n"
          "long run(long x)\n"
          "{\n"
          "    v2di a = set4((int)x, 2, 3, 4);\n"
          "    v2di b = set4(10, 20, 30, (int)(x * 3));\n"
          "    v2di c = add32(a, b);\n"
          "    v4si s = (v4si)c;\n"
          "    long r = s[0] + s[1] * 3 + s[2] * 5 + s[3] * 7;\n"
          "    v16qi bytes = (v16qi)(v4si){ 0x01020304, 0x05060708, (int)x, -1 };\n"
          "    v16qi zero = { 0 };\n"
          "    r += __builtin_ia32_pmovmskb128(bytes == zero) * 11;\n"
          "    r += __builtin_ia32_pmovmskb128((v16qi)((v16qs)bytes > (v16qs)zero));\n"
          "    v2di shifted = __builtin_ia32_psllqi128((v2di){ x, 3 }, 4);\n"
          "    r += shifted[0] + (__builtin_ia32_psrlqi128(shifted, (int)(x & 3)))[1];\n"
          "    v4si sh = __builtin_ia32_pshufd((v4si)c, 0x1b);\n"
          "    r += sh[0] - sh[3];\n"
          "    v16qi rev = __builtin_ia32_pshufb128(bytes, (v16qi){ 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 });\n"
          "    r += rev[0] * 13 + rev[15];\n"
          "    v2di al = (v2di)__builtin_ia32_palignr128((v16qi)a, (v16qi)b, 4);\n"
          "    r += al[0] ^ al[1];\n"
          "    v2di m = __builtin_ia32_pmuludq128((v4si)a, (v4si)b);\n"
          "    r += m[0] + m[1];\n"
          "    v2di logic = ~a & b | (a ^ b);\n"
          "    r += logic[0] + logic[1] - (-a)[0];\n"
          "    v4di w = widen(a, b);\n"
          "    v4di w2 = (v4di)((v32qi)w + (v32qi)w);\n"
          "    r += w2[0] + w2[3] + __builtin_ia32_pmovmskb256((v32qi)w2 == (v32qi)w);\n"
          "    v8di z = { x, 1, 2, 3, 4, 5, 6, 7 };\n"
          "    v8di z2 = z + z - (v8di){ 1, 1, 1, 1, 1, 1, 1, 1 };\n"
          "    r += z2[0] + z2[7];\n"
          "    unsigned long long k = __builtin_ia32_ucmpb512_mask((v64qi)z2, (v64qi)z, 6, -1);\n"
          "    r += __builtin_popcountll(k);\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "four-word vector shuffles from either operand, interleaves and unselected side effects",
        .argument = 17,
        .expected = INT64_C(2138508284),
        .source =
          "typedef unsigned Words __attribute__((vector_size(16)));\n"
          "static inline Words __attribute__((__always_inline__, __nodebug__)) reverse(Words a, Words b)\n"
          "{\n"
          "    return __builtin_shufflevector(a, b, 3, 2, 1, 0);\n"
          "}\n"
          "static Words seen(Words a, int *calls)\n"
          "{\n"
          "    *calls += 1;\n"
          "    return a;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    Words a = { (unsigned)x, 0x80000000u, 0x7f807755u, 13u };\n"
          "    Words b = { 0xffc02345u, 23u, 0u, 31u };\n"
          "    int calls = 0;\n"
          "    Words rows[11];\n"
          "    rows[0] = reverse(a, b);\n"
          "    rows[1] = __builtin_shufflevector(seen(a, &calls), b, 4, 5, 6, 7);\n"
          "    rows[2] = __builtin_shufflevector(a, b, 3, 1, 6, 4);\n"
          "    rows[3] = __builtin_shufflevector(a, b, 5, 7, 1, 1);\n"
          "    rows[4] = __builtin_shufflevector(a, b, 0, 4, 1, 5);\n"
          "    rows[5] = __builtin_shufflevector(a, b, 6, 2, 7, 3);\n"
          "    rows[6] = __builtin_shufflevector(a, b, 0, 5, 3, 6);\n"
          "    rows[7] = __builtin_shufflevector(a, b, 5, 5, 4, 7);\n"
          "    rows[8] = __builtin_shufflevector(a, b, -1, 5, 0, 7);\n"
          "    rows[9] = __builtin_shufflevector(a, b, 7, 2, 1, 3);\n"
          "    rows[10] = __builtin_shufflevector(a, b, 4, 3, 7, 5);\n"
          "    unsigned hash = (unsigned)calls;\n"
          "    for (int i = 0; i < 11; i++)\n"
          "    {\n"
          "        for (int j = i == 8; j < 4; j++)\n"
          "        {\n"
          "            hash = hash * 31u + rows[i][j];\n"
          "        }\n"
          "    }\n"
          "    return hash;\n"
          "}\n",
    },
    {
        .name = "compound literals: records, arrays, nested lists, designators, an anonymous record's members",
        .argument = 9,
        .expected = INT64_C(2229),
        .source =
          "typedef struct { const char* s; unsigned long n; } Str;\n"
          "typedef struct { int x, y; } P;\n"
          "typedef struct { P a, b; int t[3]; } Box;\n"
          "typedef union { struct { unsigned long long min; unsigned long long max; }; unsigned long long v[2]; } Rng;\n"
          "static unsigned long total(Str s) { return s.n + (unsigned long)s.s[0]; }\n"
          "static long sum_box(Box b) { return b.a.x + b.a.y * 2 + b.b.x * 3 + b.b.y * 4 + b.t[0] * 5 + b.t[1] * 6 + b.t[2] * 7; }\n"
          "static long area(const P* p) { return (long)p->x * p->y; }\n"
          "long run(long x)\n"
          "{\n"
          "    Str s = (Str){ \"hello\", (unsigned long)x };\n"
          "    long r = (long)total(s) + (long)total((Str){ \"abc\", 3 }) * 2;\n"
          "    r += area(&(P){ (int)x, 4 }) * 3;\n"
          "    Box b = (Box){ { 1, 2 }, .b = { .y = 7, .x = 6 }, { 10, 20, 30 } };\n"
          "    r += sum_box(b) + sum_box((Box){ 1, 2, 3, 4, 5 }) * 5;\n"
          "    int* arr = (int[]){ 5, 6, (int)x, 8 };\n"
          "    r += arr[0] + arr[2] * arr[3] + ((int[4]){ [2] = 9 })[2];\n"
          "    Rng g = { .min = (unsigned long long)x, .max = (unsigned long long)x + 10 };\n"
          "    Rng h = (Rng){ .max = 7 };\n"
          "    r += (long)(g.v[1] - g.v[0]) * 100 + (long)h.v[1] + (long)h.min + (P){ .y = (int)x }.y;\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "statement expressions: declarations, typeof, if and else, do and while, blocks, a compare-exchange",
        .argument = 5,
        .expected = INT64_C(103314456),
        .source =
          "static int calls;\n"
          "static int flaky(int n) { calls++; return calls < n ? -1 : n * 10; }\n"
          "#define retry(expr) ({ __typeof__(expr) __ret; do { __ret = (expr); } while (__ret == -1); __ret; })\n"
          "#define cas(x, k, c) ({ unsigned long _new = (c); __atomic_compare_exchange_n((unsigned long*)(x), &_new, (k), 0, 5, 5); _new; })\n"
          "long run(long x)\n"
          "{\n"
          "    long r = retry(flaky(3)) + calls;\n"
          "    int y = ({ int t = 0; if (x > 3) t = 1; else t = 2; t; });\n"
          "    int z = ({ int s = 0, i = 0; do { s += i; i++; } while (i < (int)x % 7 + 2); { int q = s * 2; s = q; } s; });\n"
          "    int k = ({ int v = (int)x; if (v) { v += 100; } v; }) + ({ int u = 1; do u *= 3; while (u < 50); u; });\n"
          "    unsigned long cell = 10;\n"
          "    unsigned long old = cas(&cell, 20, 10), old2 = cas(&cell, 30, 10);\n"
          "    long w = ({ long a = x, b = 3; a * b; }) + ({ (void)0; 5; });\n"
          "    ({ if (x == 0) ; else r += 1000; });\n"
          "    return r * 100000 + y * 10000 + z * 100 + k + (long)(old + old2 + cell) + w;\n"
          "}\n",
    },
    {
        .name = "compatible redeclarations, inherited internal linkage and an extern hiding an outer local",
        .argument = 7,
        .expected = 24,
        .source =
          "static long state = 5;\n"
          "extern long state;\n"
          "extern long table[];\n"
          "long table[2] = { 2, 3 };\n"
          "static long read_value(const long* p);\n"
          "long read_value(const long* p) { return *p; }\n"
          "struct Pair { long x, y; };\n"
          "typedef struct Pair AlignedPair __attribute__((aligned(16)));\n"
          "extern AlignedPair pair;\n"
          "struct Pair pair = { 4, 5 };\n"
          "static long read_pair(AlignedPair p);\n"
          "long read_pair(struct Pair p) { return p.x + p.y; }\n"
          "long run(long n)\n"
          "{\n"
          "    long table = n;\n"
          "    long r = table;\n"
          "    { extern long table[]; r += table[1]; }\n"
          "    return r + read_value(&state) + read_pair(pair);\n"
          "}\n",
    },
    {
        .name = "va_arg of records passed in general and vector registers",
        .argument = 11,
        .expected = INT64_C(43125),
        .source =
          "typedef struct { const char* s; unsigned long n; } Str;\n"
          "typedef struct { double x; long y; } M;\n"
          "typedef struct { float a, b; } F2;\n"
          "static long show(int count, ...)\n"
          "{\n"
          "    __builtin_va_list va;\n"
          "    __builtin_va_start(va, count);\n"
          "    long t = 0;\n"
          "    for (int i = 0; i < count; i++)\n"
          "    {\n"
          "        Str s = __builtin_va_arg(va, Str);\n"
          "        M m = __builtin_va_arg(va, M);\n"
          "        F2 f = __builtin_va_arg(va, F2);\n"
          "        t = t * 7 + (long)s.n + s.s[0] + (long)(m.x * 4) + m.y + (long)(f.a * 2) + (long)(f.b * 8);\n"
          "    }\n"
          "    __builtin_va_end(va);\n"
          "    return t;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    Str a = { \"hello\", 5 }, b = { \"world!!\", (unsigned long)x };\n"
          "    M m1 = { 1.5, 7 }, m2 = { -2.25, x };\n"
          "    F2 f1 = { 0.5f, 1.5f }, f2 = { 3.0f, 4.0f };\n"
          "    return show(1, a, m1, f1) + show(2, a, m1, f1, b, m2, f2) * 3 + show(3, a, m1, f1, b, m2, f2, a, m2, f1) * 5;\n"
          "}\n",
    },
    {
        .name = "atomics of 1, 8 and 16 bytes, rotates, popcounts and hints",
        .argument = 13,
        .expected = INT64_C(288230378836079046),
        .source =
          "typedef unsigned long long U64; typedef unsigned U32; typedef unsigned char U8;\n"
          "long run(long x)\n"
          "{\n"
          "    U64 a = (U64)x; U32 b = 0xf0; U8 c = 3;\n"
          "    unsigned __int128 big = 5, k = 5, n = ((unsigned __int128)7 << 64) | (U64)x;\n"
          "    U64 r1 = __atomic_add_fetch(&a, 5, 5), r2 = __atomic_sub_fetch(&a, 2, 5), r3 = __atomic_exchange_n(&a, 100, 5);\n"
          "    U64 r1b = __atomic_fetch_add(&a, 1, 5), r2b = __atomic_fetch_sub(&a, 1, 5);\n"
          "    U32 r4 = __atomic_fetch_or(&b, 0x0f, 5), r5 = __atomic_and_fetch(&b, 0x3c, 5), r6 = __atomic_fetch_xor(&b, 0xff, 5);\n"
          "    U32 r6b = __atomic_or_fetch(&b, 1, 5), r6c = __atomic_xor_fetch(&b, 3, 5), r6d = __atomic_fetch_and(&b, 0x7f, 5);\n"
          "    U8 r7 = __atomic_fetch_or(&c, 0x80, 5), r8 = __atomic_exchange_n(&c, 7, 5);\n"
          "    U64 expect = 100;\n"
          "    int ok1 = __atomic_compare_exchange_n(&a, &expect, 200, 0, 5, 5), ok2 = __atomic_compare_exchange_n(&a, &expect, 300, 0, 5, 5);\n"
          "    int ok3 = __atomic_compare_exchange_n(&big, &k, n, 0, 5, 5);\n"
          "    U64 rot = __builtin_rotateleft32(0x80000001u, 4) + __builtin_rotateright64(0x1234ull, 8) + __builtin_rotateleft32(0xf0000000u, (int)x & 31) + __builtin_rotateright32((U32)x, 3) + __builtin_rotateleft64((U64)x, 60);\n"
          "    __builtin_prefetch(&a);\n"
          "    __builtin_assume(x > 0);\n"
          "    return (long)(r1 + r2 * 3 + r3 * 5 + r1b + r2b + r4 + r5 * 7 + r6 * 11 + r6b + r6c * 13 + r6d + r7 * 17 + r8 + c + ok1 * 19 + ok2 * 23 + expect + ok3 * 29 + (U64)(big >> 64) + (U64)big + rot) + __builtin_popcount((unsigned)x) + __builtin_popcountll((U64)x * 0x101) + __builtin_popcountl((unsigned long)a);\n"
          "}\n",
    },
    {
        .name = "naturally aligned atomic loads and stores after stronger alignment annotations (#4304)",
        .argument = 17,
        .expected = 37,
        .loud = true,
        .source_path = "tests/tape/atomic-alignment/aligned.c",
    },
    {
        .name = "byte atomics remain aligned in packed records (#4304)",
        .argument = 17,
        .expected = 18,
        .loud = true,
        .source_path = "tests/tape/atomic-alignment/packed-byte.c",
    },
    {
        .name = "aligned atomics in a unit with #pragma pack records elsewhere (#4304)",
        .argument = 17,
        .expected = 41,
        .loud = true,
        .source_path = "tests/tape/atomic-alignment/pack-elsewhere.c",
    },
    {
        .name = "aligned atomics beside another function's reduced-alignment typedef (#4304)",
        .argument = 17,
        .expected = 18,
        .loud = true,
        .source_path = "tests/tape/atomic-alignment/unaligned-read-elsewhere.c",
    },
    {
        .name = "#pragma pack(1) records, packed bit-fields across their units, a record packed after its body",
        .argument = 3,
        .expected = INT64_C(171388),
        .source =
          "#pragma pack(push, 1)\n"
          "typedef struct { unsigned char type : 3; unsigned char vis : 2; unsigned char act : 3; unsigned short count : 12; unsigned char size[3]; unsigned char et : 4; signed int sv : 20; unsigned char last; } Def;\n"
          "typedef struct { unsigned char a : 7; unsigned short b : 14; unsigned short c : 3; unsigned char pad; } Odd;\n"
          "typedef union { unsigned char enc : 4; struct { unsigned char t : 2; unsigned short r : 9; } reg; } U;\n"
          "typedef struct { char c; long long l; short s; } Tight;\n"
          "#pragma pack(pop)\n"
          "struct Late { int events; long long data; } __attribute__((__packed__));\n"
          "static const Def table[2] = { { 5, 2, 7, 4000, { 1, 2, 3 }, 9, -12345, 77 }, { 1, 1, 1, 1, { 4, 5, 6 }, 15, 500000, 1 } };\n"
          "long run(long x)\n"
          "{\n"
          "    Def d = table[x & 1];\n"
          "    d.count = (unsigned short)(2049 + x); d.sv = -7 * (int)x; d.vis = 3;\n"
          "    Odd o = { 100, 9999, 5, 0 };\n"
          "    o.b += (unsigned short)x;\n"
          "    U u; u.reg.r = 300; u.reg.t = 2;\n"
          "    struct Late late = { 3, x };\n"
          "    Tight t = { 1, x, 2 };\n"
          "    long r = (long)sizeof(Def) * 1000 + (long)sizeof(Odd) * 100 + (long)sizeof(U) * 10 + (long)sizeof(Tight) + (long)sizeof(struct Late) * 10000;\n"
          "    r += d.type + d.vis * 2 + d.act * 3 + d.count * 5 + d.sv * 7 + d.et * 11 + d.last * 13 + o.a + o.b * 3 + o.c * 5 + u.enc + u.reg.t * 7 + u.reg.r;\n"
          "    r += late.data * 17 + t.l * 19 + (long)((char*)&t.s - (char*)&t) + (long)((char*)&late.data - (char*)&late) * 23;\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "packed bit-fields occupy both ABI eightbytes",
        .argument = 7,
        .expected = 7,
        .source =
          "struct __attribute__((packed)) A { unsigned long a : 52; int b : 31; };\n"
          "#pragma pack(push, 1)\n"
          "struct B { int a : 20; int b : 32; int c : 31; };\n"
          "#pragma pack(pop)\n"
          "__attribute__((noinline)) static long get(struct A s) { return s.b; }\n"
          "__attribute__((noinline)) static struct A make(int n) { struct A s = { 1, n }; return s; }\n"
          "__attribute__((noinline)) static long tail(struct B s) { return s.c; }\n"
          "long run(long x)\n"
          "{\n"
          "    struct A a = { 1, -(int)x }; struct B b = { 1, 2, (int)x << 22 };\n"
          "    return sizeof(a) == 11 && sizeof(b) == 11 && get(a) == -x && make(-(int)x - 2).b == -x - 2\n"
          "        && tail(b) == (x << 22) ? x : -1;\n"
          "}\n",
    },
    {
        .name = "packed and aligned enum layout and calls",
        .argument = 0,
        .expected = 409,
        .source =
          "enum __attribute__((packed)) Signed { Minus = -128, Plus = 127 };\n"
          "enum Unsigned { Low = 0, High = 255 } __attribute__((packed));\n"
          "enum __attribute__((packed)) Mixed { Below = -128, Above = 255 };\n"
          "enum __attribute__((aligned(8))) Raised { RaisedValue = 11 };\n"
          "enum __attribute__((aligned(1))) Lowered { LoweredValue = 13 };\n"
          "enum __attribute__((packed, aligned(4))) Forward;\n"
          "enum Forward { ForwardValue = 17 };\n"
          "enum __attribute__((packed)) Wide { WideHi = 0xffffffffu, WideLo = -1 };\n"
          "struct Row { char start; enum Signed s; enum Unsigned u; enum Mixed m; enum Raised a; enum Lowered b; char end; };\n"
          "static struct Row rows[2] = { { 1, Minus, High, Above, RaisedValue, LoweredValue, 2 }, { 3, Plus, Low, Below, RaisedValue, LoweredValue, 5 } };\n"
          "__attribute__((noinline)) static long get(enum Signed s, enum Unsigned u, enum Mixed m) { return s + u + m; }\n"
          "long run(long i)\n"
          "{\n"
          "    const struct Row *r = &rows[i & 1];\n"
          "    if (sizeof(enum Signed) != 1 || sizeof(enum Unsigned) != 1 || sizeof(enum Mixed) != 2 || sizeof(enum Wide) != 8) return -1;\n"
          "    if (sizeof(enum Raised) != 4 || _Alignof(enum Raised) != 8 || sizeof(enum Lowered) != 4 || _Alignof(enum Lowered) != 1) return -2;\n"
          "    if (sizeof(enum Forward) != 1 || _Alignof(enum Forward) != 4) return -3;\n"
          "    if (sizeof(struct Row) != 24 || _Alignof(struct Row) != 8 || __builtin_offsetof(struct Row, m) != 4 || __builtin_offsetof(struct Row, end) != 16) return -4;\n"
          "    return get(r->s, r->u, r->m) + r->start + r->a + r->b + r->end;\n"
          "}\n",
    },
    {
        .name = "_Alignas members and locals aligned past the frame's 16 bytes",
        .argument = 4,
        .expected = INT64_C(1050449),
        .source =
          "typedef struct { _Alignas(64) unsigned long long acc[8]; _Alignas(64) unsigned char buf[256]; unsigned n; } State;\n"
          "static void reset(State* s, long x) { for (int i = 0; i < 8; i++) s->acc[i] = (unsigned long long)(i * 3 + x); s->n = 0; }\n"
          "static unsigned long long sum(const State* s) { unsigned long long t = s->n; for (int i = 0; i < 8; i++) t += s->acc[i]; return t; }\n"
          "long run(long x)\n"
          "{\n"
          "    char pad = 1;\n"
          "    State st;\n"
          "    reset(&st, x);\n"
          "    st.n = 5;\n"
          "    st.acc[2] += 100;\n"
          "    long aligned = ((unsigned long)&st % 64) == 0 && ((unsigned long)st.buf % 64) == 0;\n"
          "    for (int k = 0; k < 3; k++) { State inner; reset(&inner, k); inner.n = (unsigned)k; aligned &= ((unsigned long)&inner % 64) == 0; st.n += (unsigned)sum(&inner); }\n"
          "    return aligned * 1000000 + (long)sum(&st) * 100 + pad + (long)_Alignof(State) + (long)sizeof(State);\n"
          "}\n",
    },
    {
        .name = "a 64-byte-aligned local record with a zero initializer",
        .argument = 9,
        .expected = INT64_C(7),
        .source =
          "typedef struct { _Alignas(64) unsigned long long lanes[24]; unsigned used; } T;\n"
          "static __attribute__((noinline)) long aligned(const void* p) { return ((unsigned long)p & 63ul) == 0; }\n"
          "static __attribute__((noinline)) long all_zero(const T* p)\n"
          "{\n"
          "    long zero = p->used == 0;\n"
          "    for (int i = 0; i < 24; i++) zero &= p->lanes[i] == 0;\n"
          "    return zero;\n"
          "}\n"
          "long run(long n)\n"
          "{\n"
          "    unsigned char before = (unsigned char)n;\n"
          "    T x = {0};\n"
          "    long zero = all_zero(&x);\n"
          "    x.lanes[23] = (unsigned long long)n;\n"
          "    return aligned(&x) + 2 * zero + 4 * (x.lanes[23] == before);\n"
          "}\n",
    },
    {
        .name = "64-byte-aligned locals with calls, string and designated array initializers, and record copies",
        .argument = 5,
        .expected = INT64_C(63),
        .source =
          "struct V { long seq[10]; char text[7]; unsigned int bits : 5; };\n"
          "struct Owner { void* pointer; long value; };\n"
          "static __attribute__((noinline)) long aligned(const void* p) { return ((unsigned long)p & 63ul) == 0; }\n"
          "static __attribute__((noinline)) long next(long* count, long value) { *count += 1; return 3 * value + 1; }\n"
          "static long initialized(const struct V* p)\n"
          "{\n"
          "    return p->seq[0] == 16 && p->seq[1] == -4 && p->seq[2] == 19 && p->seq[3] == 0 && p->seq[9] == 0 &&\n"
          "           p->text[0] == 'a' && p->text[2] == 'c' && p->text[6] == 0 && p->bits == 3;\n"
          "}\n"
          "long run(long n)\n"
          "{\n"
          "    long count = 0;\n"
          "    _Alignas(64) struct V v = { { next(&count, n), -4, next(&count, n + 1) }, \"abc\", 3 };\n"
          "    _Alignas(64) struct V copy = v;\n"
          "    _Alignas(64) long items[6] = { [1] = next(&count, n + 2), [5] = copy.seq[0] };\n"
          "    _Alignas(64) char text[145] = \"xy\";\n"
          "    _Alignas(64) long scalar = next(&count, n + 3);\n"
          "    _Alignas(64) struct Owner owner = { &owner, next(&count, n + 4) };\n"
          "    long alignment = aligned(&v) && aligned(&copy) && aligned(items) && aligned(text) && aligned(&scalar) && aligned(&owner);\n"
          "    long arrays = items[0] == 0 && items[1] == 22 && items[2] == 0 && items[3] == 0 && items[4] == 0 && items[5] == 16 && text[0] == 'x' && text[1] == 'y' && text[144] == 0;\n"
          "    long self = owner.pointer == &owner && owner.value == 28;\n"
          "    return alignment + 2 * initialized(&v) + 4 * initialized(&copy) + 8 * arrays + 16 * self + 32 * (count == 5 && scalar == 25);\n"
          "}\n",
    },
    {
        .name = "offsetof with a variable index, sizeof of casts and sums in an array's size, __func__, section(\".rodata\"), empty asm barriers",
        .argument = 6,
        .expected = INT64_C(496465),
        .source =
          "typedef struct { long a; struct { int x, y; } p[4]; unsigned long long dr[8]; } U;\n"
          "static const char* name_of(void) { return __func__; }\n"
          "static long pretty(void) { const char* p = __FUNCTION__; return p[0] + p[5]; }\n"
          "__attribute__((section(\".rodata\"))) static long writable = 3;\n"
          "long run(long x)\n"
          "{\n"
          "    long r = 0;\n"
          "    for (int n = 0; n < 4; n += 1)\n"
          "    {\n"
          "        r += (long)__builtin_offsetof(U, dr[n]) + (long)__builtin_offsetof(U, p[n].y) * 3;\n"
          "    }\n"
          "    const char* bytes = \"xyz\";\n"
          "    char tmp[sizeof(((U*)0)->p[0]) + sizeof(((const char*)bytes)[0])];\n"
          "    int* ints = (int[]){ 1, 2, 3 };\n"
          "    char tmp2[sizeof((ints + 1)[0])];\n"
          "    writable += x;\n"
          "    __asm__ __volatile__(\"\" : : : \"memory\");\n"
          "    long k = x;\n"
          "    __asm__(\"\" : \"+r\"(k));\n"
          "    return r * 1000 + name_of()[0] + pretty() + (long)sizeof(tmp) * 7 + (long)sizeof(tmp2) * 11 + writable + k;\n"
          "}\n",
    },
    {
        .name = "__PRETTY_FUNCTION__ spelled as clang does (#4345): typedef names, adjusted parameters and their bounds, va_list, callbacks, a returned pointer to a function or an array, `()`, a typedef shadowed in the body and by a parameter",
        .argument = 6,
        .expected = INT64_C(52676199383415),
        .source =
          "typedef int I;\n"
          "typedef void Fn(int);\n"
          "typedef __builtin_va_list VL;\n"
          "struct S { int x; };\n"
          "enum E { E0, E1 };\n"
          "static long hash_of(const char* s, unsigned long n)\n"
          "{\n"
          "    long r = (long)n;\n"
          "    for (unsigned long i = 0; s[i] != 0; i += 1)\n"
          "    {\n"
          "        r = (r * 131 + s[i]) & 0xffffffffffffL;\n"
          "    }\n"
          "    return r;\n"
          "}\n"
          "#define HASH() hash_of(__PRETTY_FUNCTION__, sizeof __PRETTY_FUNCTION__)\n"
          "static const char* pointer_return(void) { return __PRETTY_FUNCTION__; }\n"
          "static long from_list(VL v) { (void)v; return HASH(); }\n"
          "static long variadic(I n, ...)\n"
          "{\n"
          "    VL list;\n"
          "    __builtin_va_start(list, n);\n"
          "    long r = from_list(list) * 3 + HASH() + n;\n"
          "    __builtin_va_end(list);\n"
          "    return r;\n"
          "}\n"
          "static long adjusted(int a[static 3], const char* restrict s, char c[const 5], int (*m)[0x10]) { return HASH() + HASH() + a[0] + s[0] + c[0] + (*m)[0]; }\n"
          "static long callbacks(int (*cb)(const I), Fn f, void* (*alloc)(unsigned long)) { return HASH() + (cb != 0) + (f != 0) + (alloc != 0); }\n"
          "static long returned;\n"
          "static int (*returns_callback(I x))(const I) { returned = HASH() + x; return 0; }\n"
          "static unsigned long long qualified(const volatile I x, struct S s) { return (unsigned long long)(HASH() + x + s.x); }\n"
          "static long empty() { return HASH(); }\n"
          "static long kinds(signed char a, long int b, unsigned long long int c, short unsigned d, _Bool e, unsigned u, char** argv, const char* const* names) { return HASH() + a + b + (long)c + d + e + u + (argv != 0) + (names != 0); }\n"
          "static long tags(const struct S* p, enum E e, int z __attribute__((unused))) { return HASH() + p->x + e; }\n"
          "static int (*returns_array(void))[3] { returned += HASH(); return 0; }\n"
          "static long bounds(int u[2 + 1], const int w[sizeof(int) * 2]) { return HASH() + u[0] + w[0]; }\n"
          "static long shadowed(I x) { typedef long I; I y = x; return HASH() + y; }\n"
          "static long same(I I) { return HASH() + I; }\n"
          "long run(long x)\n"
          "{\n"
          "    const char* p = pointer_return();\n"
          "    int a[3] = { 1, 2, 3 };\n"
          "    char c[5] = { 4 };\n"
          "    int m[16] = { 5 };\n"
          "    long r = hash_of(p, 0) + variadic((int)x, 1, 2) * 5 + adjusted(a, \"s\", c, &m) * 7 + callbacks(0, 0, 0) * 11;\n"
          "    (void)returns_callback((int)x);\n"
          "    (void)returns_array();\n"
          "    struct S s = { 2 };\n"
          "    r += (long)qualified(3, s) * 13 + empty() * 17 + kinds(1, 2, 3, 4, 1, 5, 0, 0) * 19 + tags(&s, E1, 0) * 23 + returned * 29;\n"
          "    r += shadowed(x) * 31 + same((int)x) * 37 + bounds(a, m) * 41;\n"
          "    return r & 0xffffffffffffL;\n"
          "}\n",
    },
    {
        .name = "__extension__ after a parenthesis, and an internal function",
        .argument = 7,
        .expected = 61,
        .source =
          "typedef long (*step_t)(long);\n"
          "__attribute__((visibility(\"internal\"))) extern long inside(long v);\n"
          "long inside(long v) { return v * 3 + 1; }\n"
          "__attribute__((visibility(\"hidden\"))) long unseen(long v) { return v - 2; }\n"
          "static void* pass(void* p) { return p; }\n"
          "/* Lua's cast_func: the parenthesis is an expression's, not a cast's type. */\n"
          "#define cast_step(p) (__extension__ (step_t)(p))\n"
          "long run(long x)\n"
          "{\n"
          "    step_t f = cast_step(pass((void*)inside));\n"
          "    long r = f(x) + unseen(x);\n"
          "    r += (long)sizeof(__extension__ (x + 1));\n"
          "    r += (__extension__ (long)(x * 2));\n"
          "    r += __extension__ (x + 5);\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "labels' addresses and computed gotos",
        .argument = 5,
        .expected = 7862,
        .source =
          "static long interpret(const unsigned char* code, long x)\n"
          "{\n"
          "    static const void* const table[] = { &&op_add, &&op_double, &&op_dec, &&op_back_if_small, &&op_halt };\n"
          "    static void* first_table[2] = { &&op_halt, &&op_add };\n"
          "    long acc = x;\n"
          "    long steps = 0;\n"
          "    const unsigned char* pc = code;\n"
          "    void* resume = &&after_first;\n"
          "    goto *first_table[1];\n"
          "op_add:\n"
          "    acc += 3;\n"
          "    if (steps == 0)\n"
          "    {\n"
          "        steps = 1;\n"
          "        goto *resume;\n"
          "    }\n"
          "    goto *table[*pc++];\n"
          "after_first:\n"
          "    goto *table[*pc++];\n"
          "op_double:\n"
          "    acc *= 2;\n"
          "    goto *table[*pc++];\n"
          "op_dec:\n"
          "    acc -= 1;\n"
          "    goto *table[*pc++];\n"
          "op_back_if_small:\n"
          "    if (acc < 1000)\n"
          "    {\n"
          "        pc = code;\n"
          "    }\n"
          "    goto *table[*pc++];\n"
          "op_halt:\n"
          "    {\n"
          "        void* back = &&op_add;\n"
          "        return acc + steps + (back == table[0]);\n"
          "    }\n"
          "}\n"
          "/* A computed goto's operand is the whole expression after its `*`: a conditional, a sum, a comma, an assignment. */\n"
          "static int whole(int n)\n"
          "{\n"
          "    /* Reuse interpret's op_add after even takes its old label index. */\n"
          "    void* t[2] = { &&even, &&op_add };\n"
          "    void* p = t[n & 1];\n"
          "    int r = 0;\n"
          "    int k = 0;\n"
          "    goto *p + 0;\n"
          "even:\n"
          "    r += 2;\n"
          "    k += 1;\n"
          "    goto *k < 3 ? t[0] : &&op_add;\n"
          "op_add:\n"
          "    r += 3;\n"
          "    k += 1;\n"
          "    goto *k < 5 ? t[1] + 0 : &&last;\n"
          "last:\n"
          "    if (r > 12)\n"
          "    {\n"
          "        goto *r++, &&done;\n"
          "    }\n"
          "    goto *p = &&done;\n"
          "done:\n"
          "    return r * 100 + k * 10 + (p == &&done);\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    static const unsigned char code[] = { 0, 1, 2, 3, 4 };\n"
          "    return interpret(code, x) + whole((int)x) * 3 + whole((int)x + 1);\n"
          "}\n",
    },
    {
        .name = "inline assembly in general (#4247): fixed and chosen registers, named operands, a constant, memory through a pointer, a flag output, a matching input zero-extended, XMM and x87 operands, a local label and an asm goto",
        .argument = 5,
        .expected = INT64_C(3513196),
        .source =
          "static long mixed(long x, long* p)\n"
          "{\n"
          "    long a = x, b = x * 3, out;\n"
          "    __asm__(\"leaq (%1,%2,2), %0\" : \"=r\"(out) : \"a\"(a), \"b\"(b));\n"
          "    int narrow = (int)x;\n"
          "    __asm__(\"addl %[k], %[v]\" : [v] \"+r\"(narrow) : [k] \"rI\"(7));\n"
          "    __asm__(\"addq %1, %0\" : \"+m\"(*p) : \"r\"(x));\n"
          "    _Bool zero;\n"
          "    __asm__(\"testq %1, %1\" : \"=@ccz\"(zero) : \"r\"(x - 5));\n"
          "    long wide;\n"
          "    __asm__(\"\" : \"=r\"(wide) : \"0\"((signed char)-x));\n"
          "    double d = (double)x;\n"
          "    __asm__(\"addsd %1, %0\" : \"+x\"(d) : \"x\"(0.5));\n"
          "    long double v = (long double)x - 9.0L;\n"
          "    __asm__(\"fabs\" : \"+t\"(v));\n"
          "    int count = 0, n = (int)(x & 3) + 1;\n"
          "    __asm__(\"1:\\n\\taddl $5, %0\\n\\tdecl %1\\n\\tjnz 1b\" : \"+r\"(count), \"+r\"(n) : : \"cc\");\n"
          "    return out * 100000 + narrow * 1000 + *p * 10 + zero + wide * 3 + (long)(d * 2) * 7 + (long)v * 11 + count * 13;\n"
          "}\n"
          "static int which(int x)\n"
          "{\n"
          "    __asm__ goto(\"cmpl $2, %0\\n\\tje %l[two]\\n\\tjg %l1\" : : \"r\"(x) : \"cc\" : two, more);\n"
          "    return 1;\n"
          "two:\n"
          "    return 20;\n"
          "more:\n"
          "    return 300;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long kept = x * 2;\n"
          "    return mixed(x, &kept) + which((int)x) + which((int)x - 3) + which((int)x - 4);\n"
          "}\n",
    },
    {
        .name = "an asm goto within a cleanup's scope (#4247): both edges, and returns, break and continue past it",
        .argument = 5,
        .expected = INT64_C(2233444556),
        .source_path = "tests/tape/inline-assembly/cleanup-goto.c",
    },
    {
        .name = "inline assembly that moves to another section (#4247): pushsection data a numeric label reads, .previous, .data and .bss sections, and an asm goto's labels in data",
        .argument = 5,
        .expected = 205,
        .source_path = "tests/tape/inline-assembly/sections.c",
    },
    {
        .name = "inline assembly: system calls, atomics and the thread pointer",
        .argument = 5,
        .expected = 607175292,
        .source =
          "typedef unsigned long uint64_t;\n"
          "typedef unsigned long uintptr_t;\n"
          "static inline long sys0(long n)\n"
          "{\n"
          "    unsigned long ret;\n"
          "    __asm__ __volatile__ (\"syscall\" : \"=a\"(ret) : \"a\"(n) : \"rcx\", \"r11\", \"memory\");\n"
          "    return ret;\n"
          "}\n"
          "static inline long sys3(long n, long a1, long a2, long a3)\n"
          "{\n"
          "    unsigned long ret;\n"
          "    __asm__ __volatile__ (\"syscall\" : \"=a\"(ret) : \"a\"(n), \"D\"(a1), \"S\"(a2),\n"
          "                          \"d\"(a3) : \"rcx\", \"r11\", \"memory\");\n"
          "    return ret;\n"
          "}\n"
          "static inline long sys6(long n, long a1, long a2, long a3, long a4, long a5, long a6)\n"
          "{\n"
          "    unsigned long ret;\n"
          "    register long r10 __asm__(\"r10\") = a4;\n"
          "    register long r8 __asm__(\"r8\") = a5;\n"
          "    register long r9 __asm__(\"r9\") = a6;\n"
          "    __asm__ __volatile__ (\"syscall\" : \"=a\"(ret) : \"a\"(n), \"D\"(a1), \"S\"(a2),\n"
          "                          \"d\"(a3), \"r\"(r10), \"r\"(r8), \"r\"(r9) : \"rcx\", \"r11\", \"memory\");\n"
          "    return ret;\n"
          "}\n"
          "static inline int a_cas(volatile int *p, int t, int s)\n"
          "{\n"
          "    __asm__ __volatile__ (\n"
          "        \"lock ; cmpxchg %3, %1\"\n"
          "        : \"=a\"(t), \"=m\"(*p) : \"a\"(t), \"r\"(s) : \"memory\" );\n"
          "    return t;\n"
          "}\n"
          "static inline void *a_cas_p(volatile void *p, void *t, void *s)\n"
          "{\n"
          "    __asm__( \"lock ; cmpxchg %3, %1\"\n"
          "        : \"=a\"(t), \"=m\"(*(void *volatile *)p)\n"
          "        : \"a\"(t), \"r\"(s) : \"memory\" );\n"
          "    return t;\n"
          "}\n"
          "static inline int a_swap(volatile int *p, int v)\n"
          "{\n"
          "    __asm__ __volatile__(\n"
          "        \"xchg %0, %1\"\n"
          "        : \"=r\"(v), \"=m\"(*p) : \"0\"(v) : \"memory\" );\n"
          "    return v;\n"
          "}\n"
          "static inline int a_fetch_add(volatile int *p, int v)\n"
          "{\n"
          "    __asm__ __volatile__(\n"
          "        \"lock ; xadd %0, %1\"\n"
          "        : \"=r\"(v), \"=m\"(*p) : \"0\"(v) : \"memory\" );\n"
          "    return v;\n"
          "}\n"
          "static inline void a_and(volatile int *p, int v)\n"
          "{\n"
          "    __asm__ __volatile__(\n"
          "        \"lock ; and %1, %0\"\n"
          "        : \"=m\"(*p) : \"r\"(v) : \"memory\" );\n"
          "}\n"
          "static inline void a_or(volatile int *p, int v)\n"
          "{\n"
          "    __asm__ __volatile__(\n"
          "        \"lock ; or %1, %0\"\n"
          "        : \"=m\"(*p) : \"r\"(v) : \"memory\" );\n"
          "}\n"
          "static inline void a_and_64(volatile uint64_t *p, uint64_t v)\n"
          "{\n"
          "    __asm__ __volatile(\n"
          "        \"lock ; and %1, %0\"\n"
          "         : \"=m\"(*p) : \"r\"(v) : \"memory\" );\n"
          "}\n"
          "static inline void a_or_64(volatile uint64_t *p, uint64_t v)\n"
          "{\n"
          "    __asm__ __volatile__(\n"
          "        \"lock ; or %1, %0\"\n"
          "         : \"=m\"(*p) : \"r\"(v) : \"memory\" );\n"
          "}\n"
          "static inline void a_inc(volatile int *p)\n"
          "{\n"
          "    __asm__ __volatile__(\n"
          "        \"lock ; incl %0\"\n"
          "        : \"=m\"(*p) : \"m\"(*p) : \"memory\" );\n"
          "}\n"
          "static inline void a_dec(volatile int *p)\n"
          "{\n"
          "    __asm__ __volatile__(\n"
          "        \"lock ; decl %0\"\n"
          "        : \"=m\"(*p) : \"m\"(*p) : \"memory\" );\n"
          "}\n"
          "static inline void a_store(volatile int *p, int x)\n"
          "{\n"
          "    __asm__ __volatile__(\n"
          "        \"mov %1, %0 ; lock ; orl $0,(%%rsp)\"\n"
          "        : \"=m\"(*p) : \"r\"(x) : \"memory\" );\n"
          "}\n"
          "static inline void a_barrier()\n"
          "{\n"
          "    __asm__ __volatile__( \"\" : : : \"memory\" );\n"
          "}\n"
          "static inline void a_spin()\n"
          "{\n"
          "    __asm__ __volatile__( \"pause\" : : : \"memory\" );\n"
          "}\n"
          "static inline int a_ctz_64(uint64_t x)\n"
          "{\n"
          "    __asm__( \"bsf %1,%0\" : \"=r\"(x) : \"r\"(x) );\n"
          "    return x;\n"
          "}\n"
          "static inline int a_clz_64(uint64_t x)\n"
          "{\n"
          "    __asm__( \"bsr %1,%0 ; xor $63,%0\" : \"=r\"(x) : \"r\"(x) );\n"
          "    return x;\n"
          "}\n"
          "static inline uintptr_t get_tp()\n"
          "{\n"
          "    uintptr_t tp;\n"
          "    __asm__ (\"mov %%fs:0,%0\" : \"=r\" (tp) );\n"
          "    return tp;\n"
          "}\n"
          "static void *scrub(void *d, unsigned long n)\n"
          "{\n"
          "    unsigned char *q = d;\n"
          "    for (unsigned long i = 0; i < n; i += 1) q[i] = 0;\n"
          "    __asm__ __volatile__ (\"\" : : \"r\"(d) : \"memory\");\n"
          "    return d;\n"
          "}\n"
          "struct box { int pad; volatile int count; uint64_t wide; void *link; };\n"
          "long run(long x)\n"
          "{\n"
          "    struct box b = { 0, (int)x, 0xf0f0f0f0f0f0f0f0ul, 0 };\n"
          "    long r = 0;\n"
          "    r = (r * 31 + a_cas(&b.count, (int)x, 7)) % 1000000007;          /* was x: swapped in 7 */\n"
          "    r = (r * 31 + a_cas(&b.count, 100, 9)) % 1000000007;              /* isn't 100: stays 7, gives 7 */\n"
          "    r = (r * 31 + b.count) % 1000000007;\n"
          "    r = (r * 31 + a_swap(&b.count, 11)) % 1000000007;\n"
          "    r = (r * 31 + a_fetch_add(&b.count, 5)) % 1000000007;\n"
          "    a_and(&b.count, 0x1c);\n"
          "    a_or(&b.count, 0x41);\n"
          "    a_inc(&b.count);\n"
          "    a_inc(&b.count);\n"
          "    a_dec(&b.count);\n"
          "    r = (r * 31 + b.count) % 1000000007;\n"
          "    a_store(&b.count, (int)(x * 3));\n"
          "    r = (r * 31 + b.count) % 1000000007;\n"
          "    a_and_64(&b.wide, 0x00ffff0000ffff00ul);\n"
          "    a_or_64(&b.wide, 0x8000000000000001ul);\n"
          "    r = (r * 31 + (long)(b.wide % 1000003ul)) % 1000000007;\n"
          "    r = (r * 31 + (a_cas_p(&b.link, 0, &b) == 0) + (b.link == (void *)&b) * 2 + (a_cas_p(&b.link, 0, &r) == (void *)&b) * 4) % 1000000007;\n"
          "    r = (r * 31 + a_ctz_64(0x10000ul << (x & 7)) + a_clz_64(0x10000ul << (x & 7)) * 100) % 1000000007;\n"
          "    a_barrier();\n"
          "    a_spin();\n"
          "    int local[4] = { 1, 2, 3, 4 };\n"
          "    scrub(local, sizeof(local));\n"
          "    r = (r * 31 + local[0] + local[3]) % 1000000007;\n"
          "    r = (r * 31 + (sys0(39) > 0)) % 1000000007;                       /* getpid */\n"
          "    r = (r * 31 + sys3(1, -1, (long)\"x\", 1)) % 1000000007;            /* write to a bad descriptor: -EBADF */\n"
          "    long page = sys6(9, 0, 4096, 3, 0x22, -1, 0);    /* mmap: a page of its own */\n"
          "    r = (r * 31 + page % 4096 + (page > 0) * 2 + (sys3(11, page, 4096, 0) == 0) * 4 + (get_tp() != 0) + (get_tp() == get_tp())) % 1000000007;\n"
          "    return r;\n"
          "}\n",
    },
    {
        // #4248: clang's loop hints but #pragma clang loop, each before its loop, and two it drops (tokens after
        // them), which need none.
        .name = "#pragma unroll, nounroll, unroll_and_jam, nounroll_and_jam and GCC unroll",
        .argument = 10,
        .expected = 192,
        .source =
          "long run(long x)\n"
          "{\n"
          "    long s = 0;\n"
          "#pragma unroll\n"
          "    for (long i = 0; i < x; i++) s += i;\n"
          "#pragma unroll 4\n"
          "    for (long i = 0; i < x; i++) s += 2 * i;\n"
          "#pragma unroll(8)\n"
          "    while (x > 100) x -= 1;\n"
          "#pragma nounroll\n"
          "    for (long i = 0; i < 3; i++) s += x;\n"
          "#pragma unroll_and_jam 2\n"
          "    for (long i = 0; i < 2; i++) s += 1;\n"
          "#pragma nounroll_and_jam\n"
          "    for (long i = 0; i < 2; i++) s += 1;\n"
          "#pragma GCC unroll 4\n"
          "    do { s += 5; } while (0);\n"
          "#pragma unroll 0\n"
          "    for (long i = 0; i < 2; i++) s += 1;\n"
          "#pragma nounroll 4\n"
          "    s += 7;\n"
          "#pragma unroll (4) dropped\n"
          "    s += 9;\n"
          "    return s;\n"
          "}\n",
    },
    {
        // #4248: #pragma clang loop's licm, vectorize_predicate's assume_safety and vectorize_width's fixed and scalable,
        // alone and after the count, and a count in hexadecimal, as the full pipeline's table has them; clang is silent.
        .name = "#pragma clang loop's licm, assume_safety predicates and scalable widths",
        .argument = 10,
        .expected = 185,
        .loud = true,
        .source =
          "long run(long x)\n"
          "{\n"
          "    long s = 0;\n"
          "#pragma clang loop licm(disable) vectorize_predicate(assume_safety)\n"
          "    for (long i = 0; i < x; i++) s += i;\n"
          "#pragma clang loop vectorize_width(4, scalable) interleave_count(2)\n"
          "    for (long i = 0; i < x; i++) s += 3 * i;\n"
          "#pragma clang loop vectorize_width(fixed) unroll_count(0x10)\n"
          "    while (x > 5) x -= 1;\n"
          "#pragma clang loop vectorize_width(scalable)\n"
          "#pragma clang loop vectorize_predicate(disable) licm(disable)\n"
          "    do { s += x; } while (0);\n"
          "    return s;\n"
          "}\n",
    },
    {
        // #4248: a count with a `)` after it and no `(`: clang keeps the count's hint (a loop must follow) and warns.
        .name = "#pragma unroll's count with a stray parenthesis after it",
        .argument = 10,
        .expected = 48,
        .source =
          "long run(long x)\n"
          "{\n"
          "    long s = 0;\n"
          "#pragma unroll 4)\n"
          "    for (long i = 0; i < x; i++) s += i;\n"
          "#pragma unroll 1)\n"
          "    while (x > 3) x -= 1;\n"
          "    return s + x;\n"
          "}\n",
    },
    {
        // #4248: a #pragma clang assume_nonnull region of objects, a record's member and an array: clang's _Nonnull
        // pointers change nothing it makes.
        .name = "#pragma clang assume_nonnull around objects and a record",
        .argument = 10,
        .expected = 70,
        .loud = true,
        .source =
          "#pragma clang assume_nonnull begin\n"
          "long *slot;\n"
          "struct Pair\n"
          "{\n"
          "    long *first;\n"
          "    long second;\n"
          "};\n"
          "static long table[3];\n"
          "#pragma clang assume_nonnull end\n"
          "static long local;\n"
          "long run(long x)\n"
          "{\n"
          "    struct Pair pair = { &local, x };\n"
          "    slot = pair.first;\n"
          "    *slot = x * 3;\n"
          "    table[1] = *slot;\n"
          "    return local + pair.second + table[1];\n"
          "}\n",
    },
    {
        // #4248: #pragma GCC poison of a name a macro defined before it expands to, and of one in a group #if 0 skips:
        // clang reads neither from a file after the pragma, so neither is its error.
        .name = "#pragma GCC poison of names only earlier macros and skipped groups hold",
        .argument = 10,
        .expected = 15,
        .loud = true,
        .source =
          "#define OLD(x) (strange + (x))\n"
          "#define ID(a) a\n"
          "static long strange = 5;\n"
          "#pragma GCC poison strange unused_name\n"
          "#if 0\n"
          "strange unused_name\n"
          "#endif\n"
          "long run(long x)\n"
          "{\n"
          "    return ID(OLD(x));\n"
          "}\n",
    },
    {
        // #4248: #pragma pack(N) past 1 caps its records' members' alignment, an aligned attribute's too, not a record's
        // own aligned attribute; a member off its type's alignment makes the record memory's to the ABI (called as its
        // classes say it travels, as the packed records' program does); pack(0) is none.
        .name = "#pragma pack of 2, 4, 8, 16 and 0",
        .argument = 10,
        .expected = INT64_C(2563783917),
        .loud = true,
        .source =
          "#pragma pack(push, 2)\n"
          "struct T { char c; long l; short s; int i; char d; };\n"
          "#pragma pack(4)\n"
          "struct A { char c; double d; long double e; };\n"
          "struct B { char c; int i __attribute__((aligned(16))); };\n"
          "#pragma pack(8)\n"
          "struct E { char c; long double e; };\n"
          "#pragma pack(16)\n"
          "struct G { char c; long double e; };\n"
          "#pragma pack(pop)\n"
          "#pragma pack(2)\n"
          "struct U { char c; struct { long x; } in; union { short s; long l; } u; };\n"
          "struct P2 { char c; long l; };\n"
          "struct Q2 { int a; int b; };\n"
          "struct F2 { float f; double d; };\n"
          "#pragma pack(0)\n"
          "struct __attribute__((aligned(16))) C { char c; long l; };\n"
          "typedef unsigned long long u64;\n"
          "static long take(struct P2 p)\n"
          "{\n"
          "    return p.c + p.l;\n"
          "}\n"
          "static long pair(struct Q2 q)\n"
          "{\n"
          "    return q.a * 10 + q.b;\n"
          "}\n"
          "static struct P2 make(long x)\n"
          "{\n"
          "    struct P2 p = { 3, x };\n"
          "    return p;\n"
          "}\n"
          "static struct P2 tilt(struct P2 p, int k)\n"
          "{\n"
          "    p.l += p.c + k;\n"
          "    return p;\n"
          "}\n"
          "static struct Q2 sum(struct Q2 q, int k)\n"
          "{\n"
          "    q.a += q.b + k;\n"
          "    return q;\n"
          "}\n"
          "static double spread(struct F2 f, int k)\n"
          "{\n"
          "    return f.f + f.d * 2 + k;\n"
          "}\n"
          "/* The same functions called as the ABI's classes say their arguments and results travel: a record with a member off\n"
          "   its type's alignment is memory's, one whose members all are keeps their classes. */\n"
          "typedef void* (*p2_in_memory)(void*, int, long, long, long, long, u64, u64);\n"
          "typedef u64 (*q2_in_a_register)(u64, int);\n"
          "typedef double (*f2_in_memory)(int, long, long, long, long, long, u64, u64);\n"
          "static struct T table[3];\n"
          "long run(long x)\n"
          "{\n"
          "    struct T t = { 1, x, 2, 3, 4 };\n"
          "    struct A a = { 5, 1.5, 2.5L };\n"
          "    struct U u = { 6, { x }, { .l = x + 1 } };\n"
          "    struct P2 p = make(x);\n"
          "    struct Q2 q = { 7, 8 };\n"
          "\n"
          "    // The layouts, each a digit or two of a sum no larger than a long.\n"
          "    unsigned long h = 0;\n"
          "    const unsigned long layout[] = {\n"
          "        sizeof(struct T), sizeof(struct A), sizeof(struct B), sizeof(struct E), sizeof(struct G), sizeof(struct U),\n"
          "        _Alignof(struct T), _Alignof(struct A), _Alignof(struct B), _Alignof(struct E), _Alignof(struct G), _Alignof(struct C),\n"
          "        _Alignof(struct U), __builtin_offsetof(struct T, l), __builtin_offsetof(struct T, i), __builtin_offsetof(struct T, d),\n"
          "        __builtin_offsetof(struct U, u),\n"
          "    };\n"
          "    for (unsigned i = 0; i < sizeof layout / sizeof layout[0]; i++)\n"
          "    {\n"
          "        h = h * 37u + layout[i];\n"
          "    }\n"
          "    long r = (long)(h % 1000000007u);\n"
          "    for (long i = 0; i < 3; i++)\n"
          "    {\n"
          "        table[i].l = x * i;\n"
          "        table[i].i = (int)i;\n"
          "    }\n"
          "    t.l += 1;\n"
          "    long v = t.l + t.s + t.i + t.d + (long)(a.d * 2) + (long)(a.e * 2) + u.in.x + u.u.l + take(p) + pair(q) + table[2].l + table[1].i;\n"
          "    struct P2 made = { 0, 0 };\n"
          "    ((p2_in_memory)tilt)(&made, 9, 0, 0, 0, 0, (u64)5 | ((u64)x << 16), 0);\n"
          "    v = v * 31 + made.l + made.c * 1000;\n"
          "    v = v * 31 + (long)(((q2_in_a_register)sum)(((u64)6 << 32) | (u64)x, 7) & 0xffffffffu);\n"
          "    union { struct F2 f; u64 words[2]; } bits = { { 0.5f, 0 } };\n"
          "    bits.f.d = (double)x;\n"
          "    v = v * 31 + (long)(((f2_in_memory)spread)(4, 0, 0, 0, 0, 0, bits.words[0], bits.words[1]) * 4);\n"
          "    v = v * 31 + (long)(spread(bits.f, 3) * 4);\n"
          "    return r + v * 7;\n"
          "}\n",
    },
    {
        .name = "typeof of names, aliases and a protected function",
        .argument = 5,
        .expected = 172,
        .source =
          "#define weak_alias(old, new) extern __typeof(old) new __attribute__((__weak__, __alias__(#old)))\n"
          "long __twice(long v) { return v * 2; }\n"
          "weak_alias(__twice, twice);\n"
          "int __table[4] = { 3, 5, 7, 11 };\n"
          "weak_alias(__table, table);\n"
          "static long kept(long v) { return v + 100; }\n"
          "extern __typeof(kept) other __attribute__((alias(\"kept\")));\n"
          "__attribute__((visibility(\"protected\"))) long guarded(long v) { return v - 1; }\n"
          "typedef struct pair { long a; long b; } pair;\n"
          "long run(long x)\n"
          "{\n"
          "    __typeof__(x) y = x + 1;                     /* a variable's type */\n"
          "    __typeof__(__table) copy = { 1, 2, 3, 4 };   /* an array's type, not a pointer's */\n"
          "    __typeof__(pair) p = { x, y };               /* a typedef's */\n"
          "    typeof(copy) *whole = &copy;                 /* with a declarator after it */\n"
          "    long r = twice(x) + table[2] + other(x) + guarded(x);\n"
          "    r += (long)sizeof(copy) + (long)sizeof(*whole) + p.a + p.b + (*whole)[2];\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "long double: arithmetic, constants in their forms, folded NaNs",
        .argument = 5,
        .expected = INT64_C(-2085569603566717899),
        .source =
          "typedef unsigned long long u64;\n"
          "union ld { long double f; struct { u64 m; unsigned short se; } i; };\n"
          "static unsigned long bits(long double v) { union ld u; u.f = v; return (unsigned long)(u.i.m ^ (u.i.m >> 31)) + u.i.se * 131ul; }\n"
          "static long double third = 1.0L / 3, tiny = 0x1p-16445L, huge = 1.18973149535723176502e+4932L, minus = -0.1L;\n"
          "static const long double table[4] = { 1, 2.5, -3.25L, 1e-4940L };\n"
          "static long double none = 0.0L / 0.0L, both = -(1.0L / 0.0L) + 1 / 0.0L;\n"
          "long run(long x)\n"
          "{\n"
          "    long double a = x, b = 2.5L, c = 0.1L, z = 0, one = 1;\n"
          "    unsigned long r = bits(a + b);\n"
          "    r = r * 31 + bits(a - b);\n"
          "    r = r * 31 + bits(b - a);\n"
          "    r = r * 31 + bits(a * c);\n"
          "    r = r * 31 + bits(a / b);\n"
          "    r = r * 31 + bits(b / a);\n"
          "    r = r * 31 + bits(-a) + bits(+a) * 3;\n"
          "    r = r * 31 + bits(z) + bits(one) * 3 + bits(-z) * 5;           /* a zero, a one, a negative zero */\n"
          "    r = r * 31 + bits(-0.0L) + bits(a * -0.0L) * 3 + bits(0.0L) * 5 + bits(a + 1.0L) * 7 + bits(a * 2.0L) * 11;   /* and as constants */\n"
          "    r = r * 31 + bits(__builtin_infl()) + bits(__builtin_nanl(\"\")) * 3 + bits(__builtin_huge_vall()) * 5 + bits(-__builtin_infl()) * 7;\n"
          "    r = r * 31 + bits(third) + bits(tiny) * 3 + bits(huge) * 5 + bits(minus) * 7;\n"
          "    r = r * 31 + bits(table[x & 3]) + bits(table[(x + 1) & 3] * table[(x + 2) & 3]) * 3;\n"
          "    r = r * 31 + bits(1.0L / 3 - a) + bits(a * 0x1.8p0L) * 3 + bits(a + 1e4000L) * 5 + bits(c * 3.14159265358979323846264338327950288L) * 7;\n"
          "    r = r * 31 + bits((a + b) * (a - c) / (b + c) - a * b * c);\n"
          "    r = r * 31 + bits(none) + bits(both) * 3 + bits(0.0L / 0.0L) * 5 + bits(a - a / z) * 7;   /* folded NaNs, an infinity made here */\n"
          "    a += 1; b -= a; c *= b; one /= a;\n"
          "    r = r * 31 + bits(a) + bits(b) * 3 + bits(c) * 5 + bits(one) * 7;\n"
          "    return (long)r;\n"
          "}\n",
    },
    {
        .name = "long double: comparisons, conditions and NaNs",
        .argument = 5,
        .expected = INT64_C(-291656664000304401),
        .source =
          "static unsigned long compare(long double a, long double b)\n"
          "{\n"
          "    return (a < b) + (a <= b) * 2ul + (a > b) * 4ul + (a >= b) * 8ul + (a == b) * 16ul + (a != b) * 32ul;\n"
          "}\n"
          "static unsigned long branch(long double a, long double b)\n"
          "{\n"
          "    unsigned long r = 0;\n"
          "    if (a < b) r += 1;\n"
          "    if (a <= b) r += 2;\n"
          "    if (a > b) r += 4;\n"
          "    if (a >= b) r += 8;\n"
          "    if (a == b) r += 16;\n"
          "    if (a != b) r += 32;\n"
          "    if (a) r += 64;\n"
          "    if (!a) r += 128;\n"
          "    if (a && b) r += 256;\n"
          "    if (a || b) r += 512;\n"
          "    if (!(a < b) && !(b < a)) r += 1024;\n"
          "    int turns = 0;\n"
          "    for (long double i = a; i > b && turns < 8; i -= 1.5L, turns += 1) r += 2048;\n"
          "    r += (a ? 3ul : 5ul) * 65536 + (b > a ? 7ul : 11ul) * 1048576;\n"
          "    return r;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long double a = x, zero = 0, nan = zero / zero, inf = 1 / zero;\n"
          "    const long double values[6] = { a, 2.5L, -zero, nan, inf, -inf };\n"
          "    unsigned long r = 0;\n"
          "    for (int i = 0; i < 6; i += 1)\n"
          "    {\n"
          "        for (int j = 0; j < 6; j += 1)\n"
          "        {\n"
          "            r = r * 1099511628211ul + compare(values[i], values[j]) + branch(values[i], values[j]) * 64;\n"
          "        }\n"
          "    }\n"
          "    r = r * 31 + (1.0L < 2.0L) + (2.0L <= 1) * 2 + (1.5L == 1.5) * 4 + (0.1L != 0.25) * 8 + !0.0L * 16 + !!1e-4940L * 32 + (1.0L && 0.0L) * 64 + (0.0L || 2.0L) * 128;\n"
          "    r = r * 31 + (0.5L ? 3 : 5) + (0.0L ? 7 : 11) + (1.0L ? x : 2 * x) + (-0.0L ? 13 : 17) + !-0.0L * 512 + (-0.0L || 0.0L) * 1024;\n"
          "    r = r * 31 + (2.0L < 2.0L) + (2.0L <= 2.0L) * 2 + (2.0L > 2.0L) * 4 + (2.0L >= 2.0L) * 8 + (2.0L == 2.0L) * 16 + (2.0L != 2.0L) * 32 + (3.0L < 2.0L) * 64 + (3.0L > 2) * 128 + (1 >= 2.0L) * 256;\n"
          "    long double flag = a < 2.5L;\n"
          "    flag += (a == 5) + (a > 2.5L) * 2;\n"
          "    return (long)(r + (unsigned long)(flag * 1000));\n"
          "}\n",
    },
    {
        .name = "long double: conversions with every arithmetic type",
        .argument = 5,
        .expected = INT64_C(-6476219293130774663),
        .source =
          "typedef unsigned long long u64;\n"
          "union ld { long double f; struct { u64 m; unsigned short se; } i; };\n"
          "union d { double f; u64 u; };\n"
          "union f { float f; unsigned u; };\n"
          "static unsigned long bits(long double v) { union ld u; u.f = v; return (unsigned long)(u.i.m ^ (u.i.m >> 31)) + u.i.se * 131ul; }\n"
          "static unsigned long dbits(double v) { union d u; u.f = v; return (unsigned long)u.u; }\n"
          "static unsigned long fbits(float v) { union f u; u.f = v; return u.u; }\n"
          "long run(long x)\n"
          "{\n"
          "    signed char c = (signed char)(x - 70);\n"
          "    unsigned char uc = (unsigned char)(x + 200);\n"
          "    short s = (short)(x - 30000);\n"
          "    unsigned short us = (unsigned short)(x + 60000);\n"
          "    int i = (int)x - 2000000000;\n"
          "    unsigned u = (unsigned)x + 4000000000u;\n"
          "    long l = x - 9000000000000000000L;\n"
          "    u64 ul = (u64)x + 18000000000000000000ull;\n"
          "    u64 low = (u64)x;\n"
          "    float f = x * 0.37f;\n"
          "    double d = x * 0.3701;\n"
          "    _Bool t = x > 3;\n"
          "    /* From objects of every arithmetic type, */\n"
          "    unsigned long r = bits(c);\n"
          "    r = r * 31 + bits(uc);\n"
          "    r = r * 31 + bits(s);\n"
          "    r = r * 31 + bits(us);\n"
          "    r = r * 31 + bits(i);\n"
          "    r = r * 31 + bits(u);\n"
          "    r = r * 31 + bits(l);\n"
          "    r = r * 31 + bits(ul);\n"
          "    r = r * 31 + bits(low);\n"
          "    r = r * 31 + bits(f);\n"
          "    r = r * 31 + bits(d);\n"
          "    r = r * 31 + bits(t);\n"
          "    /* from values in registers, and from a condition. */\n"
          "    r = r * 31 + bits(i + 1) + bits(u + 1u) * 3 + bits(l + 1) * 5 + bits(ul + 1) * 7 + bits(f + 1) * 11 + bits(d + 1) * 13 + bits(x > 5) * 17 + bits((short)(s + 1)) * 19 + bits(low * 3) * 23;\n"
          "    /* To every arithmetic type: truncated toward zero, and past 2^63 for an unsigned one. */\n"
          "    long double v = x * 1.37L - 3, w = -v, big = v * 4e18L, zero = 0, tiny = 0x1p-16445L;\n"
          "    r = r * 31 + (unsigned long)(signed char)v + (unsigned long)(signed char)w * 3 + (unsigned long)(unsigned char)v * 5;\n"
          "    r = r * 31 + (unsigned long)(short)(v * 1000) + (unsigned long)(short)(w * 1000) * 3 + (unsigned long)(unsigned short)(v * 9000) * 5;\n"
          "    r = r * 31 + (unsigned long)(int)(v * 1e8L) + (unsigned long)(int)(w * 1e8L) * 3 + (unsigned long)(unsigned)(v * 9e8L) * 5;\n"
          "    r = r * 31 + (unsigned long)(long)(v * 1e18L) + (unsigned long)(long)(w * 1e18L) * 3;\n"
          "    r = r * 31 + ((u64)big >> 3) + (u64)v * 3 + ((u64)(big - v * 1e18L) >> 7) * 5 + ((u64)9223372036854775808.0L >> 9) * 7 + ((u64)18446744073709551615.0L >> 11) * 11;\n"
          "    r = r * 31 + bits(18446744073709551615ull) + bits(9223372036854775808ull) * 3 + bits(v * 18446744073709551615ull) * 5 + bits(-1) * 7 + bits(4000000000u) * 11;\n"
          "    r = r * 31 + fbits((float)(v / 3)) + dbits((double)(v / 3)) * 3 + fbits((float)1.1L) * 5 + dbits((double)1.1L) * 7;\n"
          "    /* One rounding where two would differ; and a folded invalid operation's NaN is the positive one in every format. */\n"
          "    r = r * 31 + fbits((float)0x1.000001000000001p0L) + (dbits(0.0 / 0.0) >> 13) * 3 + fbits(0.0f / 0.0f) * 5 + (dbits(-(0.0 / 0.0)) >> 17) * 7;\n"
          "    r = r * 31 + (_Bool)v + (_Bool)zero * 2 + (_Bool)tiny * 4 + (_Bool)0.0L * 8 + (_Bool)0.1L * 16;\n"
          "    int n = 3;\n"
          "    n *= 1.5L;\n"
          "    d += 0.5L;\n"
          "    f -= v;\n"
          "    c += 2.9L;\n"
          "    r = r * 31 + (unsigned long)n + dbits(d) * 3 + fbits(f) * 5 + (unsigned long)c * 7;\n"
          "    r = r * 31 + (unsigned long)(int)2.9L + (unsigned long)(int)-2.9L * 3 + (unsigned long)sizeof(long double) * 5 + (unsigned long)_Alignof(long double) * 7 + (unsigned long)sizeof(v + 1) * 11;\n"
          "    return (long)r;\n"
          "}\n",
    },
    {
        .name = "a final long double return and a conditional return from main",
        .argument = 5,
        .expected = INT64_C(77),
        .source =
          "static int enabled;\n"
          "int main(void)\n"
          "{\n"
          "    if (enabled)\n"
          "        return 7;\n"
          "}\n"
          "static long double magnitude(long x)\n"
          "{\n"
          "    if (x < 0)\n"
          "    {\n"
          "        return (long double)-x;\n"
          "    }\n"
          "    return (long double)x + 0.5L;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    enabled = 0;\n"
          "    long result = main();\n"
          "    enabled = 1;\n"
          "    result += main();\n"
          "    for (long i = 0; i < 16; ++i)\n"
          "    {\n"
          "        result += (long)magnitude(i - x);\n"
          "    }\n"
          "    return result;\n"
          "}\n",
    },
    {
        .name = "a record's __float128 member keeps its known layout",
        .argument = 7,
        .expected = 7,
        .source =
          "struct Q { char first; __float128 value; char last; };\n"
          "static const struct Q rows[2] = { { .first = 11, .last = 23 }, { .first = 37, .last = 41 } };\n"
          "long run(long x)\n"
          "{\n"
          "    return sizeof(struct Q) == 48 && _Alignof(struct Q) == 16 && __builtin_offsetof(struct Q, value) == 16\n"
          "        && __builtin_offsetof(struct Q, last) == 32 && rows[x & 1].first + rows[x & 1].last == 78 ? x : -1;\n"
          "}\n",
    },
    {
        // Records of 16 bytes with a __float128 in them leave the path where they are passed or returned (#4096), not
        // where they are only copied.
        .name = "records of 16 bytes with a __float128 in them, copied",
        .argument = 7,
        .expected = 137,
        .source =
          "struct quad { __float128 v; };\n"
          "union either { __float128 v; long l[2]; };\n"
          "static union either rows[2];\n"
          "static struct quad quads[2];\n"
          "long run(long x)\n"
          "{\n"
          "    union either a;\n"
          "    a.l[0] = x;\n"
          "    a.l[1] = 3;\n"
          "    rows[x & 1] = a;\n"
          "    union either b = rows[x & 1];\n"
          "    struct quad q = quads[0];\n"
          "    quads[1] = q;\n"
          "    return b.l[0] * 10 + b.l[1] + (long)sizeof(q) + (long)_Alignof(union either) + (long)sizeof(quads);\n"
          "}\n",
    },
    {
        .name = "long double: arguments on the stack, results on the x87 stack, variable arguments",
        .argument = 5,
        .expected = INT64_C(-506561731942268889),
        .source =
          "typedef unsigned long long u64;\n"
          "typedef __builtin_va_list va_list;\n"
          "union ld { long double f; struct { u64 m; unsigned short se; } i; };\n"
          "struct pair { int a; long double x; char c; };\n"
          "static unsigned long bits(long double v) { union ld u; u.f = v; return (unsigned long)(u.i.m ^ (u.i.m >> 31)) + u.i.se * 131ul; }\n"
          "static long double add(long double a, long double b) { return a + b; }\n"
          "static long double scale(long double a, long double b) { return a * b; }\n"
          "/* A long double between arguments that take every register, and after stack arguments of 8 bytes. */\n"
          "static long double mixed(int i, long double a, double d, long double b, float f, u64 u) { return a * i + b / d - f + u; }\n"
          "static long double many(long double a, int i1, int i2, int i3, int i4, int i5, int i6, int i7, long double b, double d1, double d2, double d3, double d4, double d5, double d6, double d7, double d8, double d9, long double c)\n"
          "{\n"
          "    return a + i1 + i2 * 2 + i3 * 3 + i4 * 4 + i5 * 5 + i6 * 6 + i7 * 7 + b * 8 + d1 + d2 * 2 + d3 * 3 + d4 * 4 + d5 * 5 + d6 * 6 + d7 * 7 + d8 * 8 + d9 * 9 + c * 10;\n"
          "}\n"
          "static long double sum(int n, ...)\n"
          "{\n"
          "    va_list ap;\n"
          "    __builtin_va_start(ap, n);\n"
          "    long double s = 0;\n"
          "    for (int i = 0; i < n; i += 1)\n"
          "    {\n"
          "        if (i % 3 == 0) s += __builtin_va_arg(ap, long double) * (i + 1);\n"
          "        else if (i % 3 == 1) s += __builtin_va_arg(ap, int);\n"
          "        else s += __builtin_va_arg(ap, double);\n"
          "    }\n"
          "    __builtin_va_end(ap);\n"
          "    return s;\n"
          "}\n"
          "static struct pair twice(struct pair p) { p.x = p.x * 2 + p.a; return p; }\n"
          "static long double factorial(int n) { return n <= 1 ? 1.0L : n * factorial(n - 1); }\n"
          "static double narrow(long double v) { return v; }\n"
          "static long takes_int(int v, unsigned char c, _Bool b) { return v * 100 + c * 10 + b; }\n"
          "static double takes_double(double d, float f) { return d * 4 + f; }\n"
          "static int whole(long double v) { return v; }\n"
          "static long double wide(int v) { return v; }\n"
          "static long double silent(long double v) { if (v > 100) return v; return 0; }\n"
          "static void out(long double* r, long double v) { *r = v; }\n"
          "static long double (*chosen)(long double, long double) = scale;\n"
          "long run(long x)\n"
          "{\n"
          "    long double a = x, b = 0.75L;\n"
          "    unsigned long r = bits(add(a, b));\n"
          "    r = r * 31 + bits(add(scale(a, b), add(b, 1)));\n"
          "    r = r * 31 + bits(mixed(3, a, 2.0, b, 0.25f, 18446744073709551615ull));\n"
          "    r = r * 31 + bits(many(a, 2, 3, 4, 5, 6, 7, 8, b, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19.5L));\n"
          "    r = r * 31 + bits(sum(7, a, 2, 3.5, b, 5, 6.5, 7.5L));\n"
          "    r = r * 31 + bits(sum(1, 2.5L)) + bits(sum(4, 1.0L, (int)x, 0.5, a));\n"
          "    /* Past the registers: the sixth int of these is 8 bytes of the stack, and the long double after it is aligned. */\n"
          "    r = r * 31 + bits(sum(19, a, 1, 1.5, b, 2, 2.5, a, 3, 3.5, b, 4, 4.5, a, 5, 5.5, b, 6, 6.5, 0.125L));\n"
          "    /* A long double for a parameter of another type. */\n"
          "    r = r * 31 + (unsigned long)takes_int(a * 2.9L, a * 50.7L, a * 0.01L) + (unsigned long)(takes_double(a / 3, b / 7) * 1e9) * 3;\n"
          "    struct pair p = { 7, a, 'q' };\n"
          "    struct pair q = twice(p);\n"
          "    r = r * 31 + bits(q.x) + (unsigned long)q.a * 3 + (unsigned long)q.c * 5;\n"
          "    r = r * 31 + bits(factorial(20)) + bits(factorial((int)x));\n"
          "    r = r * 31 + (unsigned long)(narrow(a / 3) * 1e6) + (unsigned long)whole(a * 2.9L) * 3 + bits(wide((int)x - 9)) * 5;\n"
          "    r = r * 31 + bits(chosen(a, b)) + bits((x > 3 ? add : scale)(a, 3));\n"
          "    r = r * 31 + bits(silent(a + 200)) + bits(add(1, 2)) * 3 + bits(add(x, 0.5)) * 5 + bits(add(x > 2, b)) * 7;\n"
          "    long double kept;\n"
          "    out(&kept, add(a, a));\n"
          "    (void)add(a, b);\n"
          "    (void)silent(1);\n"
          "    return (long)(r * 31 + bits(kept));\n"
          "}\n",
    },
    {
        .name = "long double: static objects, members, ++ and --, conditionals",
        .argument = 5,
        .expected = INT64_C(7252941138050928832),
        .source =
          "typedef unsigned long long u64;\n"
          "union ld { long double f; struct { u64 m; unsigned short se; } i; };\n"
          "struct point { long double x, y; int n; };\n"
          "struct table { struct point p[3]; long double* q; };\n"
          "static unsigned long bits(long double v) { union ld u; u.f = v; return (unsigned long)(u.i.m ^ (u.i.m >> 31)) + u.i.se * 131ul; }\n"
          "long double forms[8] = { 0.5L, 1.L, .5L, 1e4000L, 0x1.8p0L, 1e-4940L, -0.0L, 3.14159265358979323846264338327950288L };\n"
          "static const long double folded = (1.0L + 2) * 3 - 4 / 8.0L + (long double)(int)2.9L + (double)1.1L + -(-2.5L) + (1.0L < 2.0L);\n"
          "static double from_wide = 1.1L;\n"
          "static float from_wide_f = 1.1L;\n"
          "static int from_wide_i = (int)2.9L;\n"
          "static unsigned char from_wide_c = (unsigned char)250.5L;\n"
          "static long double from_int = 7, from_float = 1.5f, from_double = 2.25;\n"
          "static _Bool from_wide_b = (_Bool)0.1L;\n"
          "static struct point origin = { 1.5L, -2, 3 };\n"
          "static long double grid[2][2] = { { 1, 2 }, { 3, 4.5L } };\n"
          "static long double counter(void) { static long double acc = 0.25L; acc = acc * 2 + 1; return acc; }\n"
          "static long double through(struct table* t, int i) { t->p[i].x += t->p[i - 1].y; t->p[i].y = t->p[i].x * *t->q; return t->p[i].y - t->p[i].n; }\n"
          "static long double mixes(long double* p, int i, unsigned u, signed char c, float f) { p[i] += u; p[i] *= c; p[i] -= f; p[i] /= u; return p[i] + p[i - 1]; }\n"
          "static long double steps(long double* p) { long double a = (*p)++; long double b = ++*p; long double c = (*p)--; long double d = --*p; return a + 10 * b + 100 * c + 1000 * d; }\n"
          "static long double choose(int c, long double a, int i, double d)\n"
          "{\n"
          "    long double r = c ? a : a + 1;\n"
          "    r += c ? a : i;\n"
          "    r += c ? a : d;\n"
          "    r += (1 ? a : i) + (0 ? a : i) + (1 ? i : a) + (0 ? i : a);\n"
          "    r += (1 ? 7 : a) / 2 + (0 ? a : 9) / 2 + sizeof(1 ? i : a);         /* a constant condition's arm is a long double too */\n"
          "    r += c > 1 ? (c > 2 ? a * 2 : a * 3) : (c > 0 ? a * 5 : a * 7);\n"
          "    return r;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    unsigned long r = 0;\n"
          "    for (int i = 0; i < 8; i += 1) r = r * 31 + bits(forms[i]);\n"
          "    r = r * 31 + bits(folded) + bits(from_int) * 3 + bits(from_float) * 5 + bits(from_double) * 7;\n"
          "    r = r * 31 + (unsigned long)(from_wide * 1e15) + (unsigned long)(from_wide_f * 1e6f) * 3 + (unsigned long)from_wide_i * 5 + from_wide_c * 7ul + from_wide_b * 11ul;\n"
          "    r = r * 31 + bits(origin.x) + bits(origin.y) * 3 + bits(grid[x & 1][(x >> 1) & 1]) * 5 + bits(grid[1][1] + grid[0][0]) * 7;\n"
          "    r = r * 31 + bits(counter()) + bits(counter()) * 3;\n"
          "    long double m = 1.5L;\n"
          "    struct table t = { { { 1, 2, 3 }, { 4, 5, 6 }, { 7, 8, 9 } }, &m };\n"
          "    r = r * 31 + bits(through(&t, 1)) + bits(through(&t, 2)) * 3 + bits(t.p[2].x) * 5;\n"
          "    long double v = x;\n"
          "    r = r * 31 + bits(steps(&v)) + bits(v) * 3;\n"
          "    for (int c = 0; c < 4; c += 1) r = r * 31 + bits(choose(c, v + 0.5L, 3, 2.5));\n"
          "    long double pair[2] = { 1.5L, v };\n"
          "    r = r * 31 + bits(mixes(pair, 1, 3000000000u, -7, 0.25f)) + bits(pair[1]) * 3;\n"
          "    long double local[4] = { x, 2.5L };\n"
          "    struct point here = { 1.5L, x };\n"
          "    r = r * 31 + bits(local[0] + local[1] + local[2] + local[3] + here.x + here.y + here.n);\n"
          "    long double first, second;\n"
          "    first = second = v * 2;\n"
          "    r = r * 31 + bits(first + second) + bits((v += 1, v * 2)) * 3;\n"
          "    long double* p = &first;\n"
          "    *p *= *p;\n"
          "    p[0] -= 0.125L;\n"
          "    r = r * 31 + bits(first) + (unsigned long)_Generic(first + 1, long double: 13, default: 17) + (unsigned long)_Generic(1.0L, long double: 19, default: 23);\n"
          "    return (long)r;\n"
          "}\n",
    },
    {
        .name = "long double: records that hold one, by the classes the ABI gives them",
        .argument = 5,
        .expected = INT64_C(-8903551427724325472),
        .source =
          "typedef unsigned long long u64;\n"
          "/* Records of 16 bytes that hold a long double, by the ABI's classes: a union with integers in both eightbytes is two\n"
          "   general registers'; one with integers in the first alone is memory's, as is a record that is the long double and\n"
          "   nothing else (which this path doesn't return); a longer record is memory's by its size. */\n"
          "union shape { long double f; struct { u64 m; unsigned short se; } i; };\n"
          "union both { long double f; long i; };\n"
          "struct wrapped { long double v; };\n"
          "struct outer { union shape u; };\n"
          "struct tail { long double v; int n; };\n"
          "struct words { u64 low; u64 high; };\n"
          "union narrow { long double f; int b : 7; };          /* an integer in the first eightbyte alone, as a bit-field */\n"
          "struct holder { struct wrapped w; };                 /* long doubles and nothing else, a level down and in an array */\n"
          "union twin { long double f; long double g[1]; };\n"
          "static union shape flip(union shape u) { u.i.se ^= 0x8000; return u; }\n"
          "static u64 fold(union shape u) { return u.i.m * 3 + u.i.se; }\n"
          "static long first(union both b) { return b.i; }\n"
          "static union both pick(union both b, int which) { if (which) b.i += 1; else b.f = b.f * 3; return b; }\n"
          "static long double unwrap(int a, struct wrapped w, int b) { return w.v * a + b; }\n"
          "static struct outer nest(int a, struct outer o, long double z) { o.u.f = o.u.f * a + z; return o; }\n"
          "static struct tail more(struct tail t) { t.v = t.v * 2; t.n += 1; return t; }\n"
          "static union narrow bump(union narrow n) { n.b += 9; return n; }\n"
          "static long double inner(int a, struct holder h, union twin t) { return h.w.v * a + t.g[0]; }\n"
          "/* The same functions called as the classes say their arguments and results travel. */\n"
          "typedef struct words (*in_registers)(u64, u64);\n"
          "typedef u64 (*words_in_registers)(u64, u64);\n"
          "typedef long (*on_the_stack)(long, long, long, long, long, long, long, long);\n"
          "typedef void* (*result_in_memory)(void*, long, long, long, long, long, long, long);\n"
          "typedef long double (*wrapped_on_the_stack)(int, int, long, long, long, long, u64, u64);\n"
          "typedef long double (*two_on_the_stack)(int, long, long, long, long, long, u64, u64, u64, u64);\n"
          "long run(long x)\n"
          "{\n"
          "    union shape u; u.f = x; u = flip(u);\n"
          "    union both b; b.f = x; b = pick(b, 0);\n"
          "    union both c; c.f = 0; c.i = x; c = pick(c, 1);\n"
          "    struct wrapped w = { x + 0.5L };\n"
          "    struct outer o; o.u.f = x; o = nest(3, o, 0.25L);\n"
          "    struct tail t = { x, 3 }; t = more(t);\n"
          "    unsigned long r = (unsigned long)(long)(u.f * 10) + (unsigned long)(long)(b.f * 100) * 31 + (unsigned long)c.i * 961 + (unsigned long)(unwrap(2, w, 1) * 4) * 29791 + (unsigned long)(o.u.f * 8) * 923521 + (unsigned long)(t.v * 16 + t.n) * 28629151;\n"
          "    const struct words flipped = ((in_registers)flip)(0xc000000000000000ull, 0x4001);\n"
          "    r = r * 1099511628211ul + flipped.low + flipped.high;\n"
          "    r = r * 1099511628211ul + ((words_in_registers)fold)((u64)x, 7);\n"
          "    r = r * 1099511628211ul + (unsigned long)((on_the_stack)first)(1, 2, 3, 4, 5, 6, x * 11, 8);\n"
          "    union both made;\n"
          "    made.f = 0;\n"
          "    void* const where = ((result_in_memory)pick)(&made, 1, 2, 3, 4, 5, 6, x * 13);\n"
          "    r = r * 1099511628211ul + (unsigned long)made.i + (where == (void*)&made);\n"
          "    r = r * 1099511628211ul + (unsigned long)(((wrapped_on_the_stack)unwrap)(3, 4, 0, 0, 0, 0, 0xa000000000000000ull, 0x4001) * 2);\n"
          "    union narrow n;\n"
          "    n.f = 0;\n"
          "    n.b = (int)x;\n"
          "    n = bump(n);\n"
          "    void* const there = ((result_in_memory)bump)(&made, 1, 2, 3, 4, 5, 6, x * 3);\n"
          "    r = r * 1099511628211ul + (unsigned long)n.b + (unsigned long)(made.i & 127) * 131 + (there == (void*)&made) * 17161ul;\n"
          "    struct holder h = { { x + 0.25L } };\n"
          "    union twin tw;\n"
          "    tw.f = x;\n"
          "    r = r * 1099511628211ul + (unsigned long)(inner(2, h, tw) * 4) + (unsigned long)(((two_on_the_stack)inner)(3, 0, 0, 0, 0, 0, 0xa000000000000000ull, 0x4001, 0xc000000000000000ull, 0x4000) * 2) * 31;\n"
          "    return (long)r;\n"
          "}\n",
    },
    {
        .name = "packed records, by the classes the ABI gives them",
        .argument = 5,
        .expected = INT64_C(7640962008844291417),
        .source =
          "typedef unsigned long long u64;\n"
          "/* Packed records, by the ABI's classes: one whose members are where their types' alignments put them keeps their\n"
          "   classes; one with a member off its alignment is memory's. */\n"
          "struct __attribute__((packed)) even { int a; int b; };\n"
          "struct __attribute__((packed)) odd { char c; int b; };\n"
          "struct late { double d; float f; } __attribute__((packed));\n"
          "union __attribute__((packed)) bytes { int i; char c[5]; };\n"
          "static struct even sum(struct even x, int k) { x.a += x.b + k; return x; }\n"
          "static struct odd tilt(struct odd x, int k) { x.b += x.c + k; return x; }\n"
          "static struct late grow(struct late x, int k) { x.d += x.f + k; return x; }\n"
          "static union bytes step(union bytes x, int k) { x.i += k; return x; }\n"
          "/* The same functions called as the classes say their arguments and results travel. */\n"
          "typedef u64 (*even_in_a_register)(u64, int);\n"
          "typedef void* (*odd_in_memory)(void*, int, long, long, long, long, u64);\n"
          "typedef double (*late_in_vector_registers)(double, float, int);\n"
          "typedef u64 (*bytes_in_a_register)(u64, int);\n"
          "long run(long x)\n"
          "{\n"
          "    struct even e = { (int)x, 2 }; e = sum(e, 10);\n"
          "    struct odd o = { 3, (int)x }; o = tilt(o, 20);\n"
          "    struct late l = { x + 0.5, 1.25f }; l = grow(l, 30);\n"
          "    union bytes b; b.i = (int)x; b.c[4] = 7; b = step(b, 40);\n"
          "    unsigned long r = (unsigned long)e.a + (unsigned long)e.b * 31 + (unsigned long)o.b * 961 + (unsigned long)o.c * 29791 + (unsigned long)(l.d * 4) * 923521 + (unsigned long)b.i * 28629151 + (unsigned long)b.c[4] * 887503681;\n"
          "    r = r * 1099511628211ul + ((even_in_a_register)sum)(((u64)5 << 32) | (u64)x, 7);\n"
          "    struct odd made = { 0, 0 };\n"
          "    void* const where = ((odd_in_memory)tilt)(&made, 9, 0, 0, 0, 0, ((u64)x << 8) | 4);\n"
          "    r = r * 1099511628211ul + (unsigned long)made.b + (unsigned long)made.c * 31 + (where == (void*)&made) * 961ul;\n"
          "    r = r * 1099511628211ul + (unsigned long)(((late_in_vector_registers)grow)(x + 0.25, 2.5f, 3) * 8);\n"
          "    r = r * 1099511628211ul + (((bytes_in_a_register)step)((u64)x | ((u64)9 << 32), 11) & 0xffffffffffull);\n"
          "    return (long)r;\n"
          "}\n",
    },
    {
        .name = "a transparent union of pointers, passed as its first member",
        .argument = 5,
        .expected = INT64_C(40576),
        .source =
          "/* glibc's __SOCKADDR_ARG: a parameter of the typedef's type takes a pointer of any member's type, in the\n"
          "   register a pointer takes. */\n"
          "struct in4 { int family; int address; };\n"
          "struct in6 { int family; long address[2]; };\n"
          "typedef union { struct in4* restrict v4; struct in6* restrict v6; const void* any; } Address __attribute__((__transparent_union__));\n"
          "typedef long (*TakeAddress)(Address, int);\n"
          "static long family_of(void* p, int k) { return *(int*)p * 100 + k; }\n"
          "extern long elsewhere(Address a, int k);\n"
          "long run(long x)\n"
          "{\n"
          "    TakeAddress volatile take = (TakeAddress)family_of;\n"
          "    struct in4 a = { (int)x, 7 };\n"
          "    struct in6 b = { (int)x + 2, { 1, 2 } };\n"
          "    return take(&a, 1) + take(&b, 20) * 3 + take((const void*)&b, 300) * 5 + elsewhere(&b, 4000) * 7 + (long)sizeof(Address);\n"
          "}\n"
          "long elsewhere(Address a, int k) { TakeAddress volatile take = (TakeAddress)family_of; return take(a, k + 1); }\n",
    },
    {
        .name = "vectors of 32 and 64 bytes, as aligned as they are large, passed and returned by value",
        .argument = 6,
        .expected = INT64_C(905),
        .source =
          "/* immintrin.h's types: a vector is as aligned as it is large, and goes to a function in a vector register\n"
          "   (a record aligned past 16 bytes, which the path leaves, is another thing). */\n"
          "typedef long long v4di __attribute__((__vector_size__(32), __aligned__(32)));\n"
          "typedef double v4df __attribute__((__vector_size__(32), __aligned__(32)));\n"
          "typedef long long v8di __attribute__((__vector_size__(64), __aligned__(64)));\n"
          "static inline v4di __attribute__((__always_inline__, __nodebug__)) add4(v4di a, v4di b) { return a + b; }\n"
          "static v4di mix4(long k, v4di a, v4di b, double scale, v4df f) { v4di r = a - b; return r + (v4di){ k, 0, 0, (long)(f[1] * scale) }; }\n"
          "static v8di twice8(v8di a, int k) { v8di r = a + a; return r - (v8di){ 0, 0, 0, 0, 0, 0, 0, k }; }\n"
          "long run(long x)\n"
          "{\n"
          "    v4di a = { x, 2, 3, 4 };\n"
          "    v4di b = { 10, 20, 30, x * 3 };\n"
          "    v4di c = add4(a, b);\n"
          "    v4di d = mix4(x, c, a, 2.5, (v4df){ 1.5, (double)x, 3.5, 4.5 });\n"
          "    v8di z = { x, 1, 2, 3, 4, 5, 6, 7 };\n"
          "    v8di w = twice8(z, (int)x);\n"
          "    return c[0] + c[3] * 3 + d[0] * 5 + d[2] * 7 + d[3] * 9 + w[0] * 11 + w[7] * 13;\n"
          "}\n",
    },
    {
        .name = "a record or an enum defined where a type name is read: bit casts through unions, sizeof, a cast, compound literals",
        .argument = 6,
        .expected = INT64_C(20251547782281),
        .source =
          "/* A record or an enum defined where a type name is read: musl's bit casts, a cast's, sizeof's, a compound literal's. */\n"
          "typedef unsigned int u32;\n"
          "typedef unsigned long u64;\n"
          "#define asuint(f) ((union { float _f; u32 _i; }){ f })._i\n"
          "#define asfloat(i) ((union { u32 _i; float _f; }){ i })._f\n"
          "#define asuint64(f) ((union { double _f; u64 _i; }){ f })._i\n"
          "#define asdouble(i) ((union { u64 _i; double _f; }){ i })._f\n"
          "static float next_float(float f) { return asfloat(asuint(f) + 1); }\n"
          "static double scale(double d, int k) { return asdouble(asuint64(d) + ((u64)k << 52)); }\n"
          "static long tagged(long x)\n"
          "{\n"
          "    long n = (long)sizeof(struct pair { long a; char b; });\n"
          "    struct pair p = { x, 3 };\n"
          "    return n + p.a * 2 + p.b + (long)_Alignof(struct pair);\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long r = asuint((float)x) % 1000;\n"
          "    r = r * 31 + (long)(next_float((float)x) > (float)x);\n"
          "    r = r * 31 + (long)scale((double)x, 3);\n"
          "    r = r * 31 + (long)(asuint64(-0.0) >> 63);\n"
          "    r = r * 31 + tagged(x);\n"
          "    r = r * 31 + (long)sizeof(union { char c[7]; short s; });\n"
          "    r = r * 31 + (long)(enum { low = 3, high = 9 })(x + high) + low;\n"
          "    r = r * 31 + ((struct { int a, b; }){ (int)x, 4 }).b + ((struct point { short x, y; }){ 1, (short)x }).y;\n"
          "    struct point q = { 5, 6 };\n"
          "    return r + q.x * q.y;\n"
          "}\n",
    },
    {
        .name = "compound literals of scalar types: their values, their addresses, assigned, a long double's, in a statement expression's declaration",
        .argument = 6,
        .expected = INT64_C(15104342741356568),
        .source =
          "/* A compound literal of a scalar type: an object of that type, initialized as one, whose value and address are its\n"
          "   own. */\n"
          "static long deref(const long* p) { return *p; }\n"
          "static void bump(int* p) { *p += 3; }\n"
          "long run(long x)\n"
          "{\n"
          "    long r = (int){ (int)x } + (long){ x * 2 };\n"
          "    r = r * 31 + deref(&(long){ x + 7 });\n"
          "    int* p = &(int){ 5 };\n"
          "    bump(p);\n"
          "    r = r * 31 + *p;\n"
          "    r = r * 31 + (long)(double){ x } * 2 + (long)((float){ 1.5f } * 4);\n"
          "    r = r * 31 + (unsigned char){ (unsigned char)(x + 250) };\n"
          "    r = r * 31 + ((_Bool){ x } + (_Bool){ 0 });\n"
          "    const char* s = (const char*){ \"tape\" };\n"
          "    r = r * 31 + s[2];\n"
          "    r = r * 31 + ((int){ 1 } = (int)x);\n"
          "    r = r * 31 + (long)((long double){ x } * 3);\n"
          "    r = r * 31 + (enum { first = 2, second }){ second };\n"
          "    for (int i = 0; i < 3; i++) r += (int){ i } * (int){ i + 1 };\n"
          "    r = r * 31 + ({ int v = { (int)x }; long w = { v + 1 }; v + w; });\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "a function's name in parentheses, where a macro of that name takes arguments",
        .argument = 6,
        .expected = INT64_C(357989541),
        .source =
          "/* A function's name in parentheses, written so where a macro of that name takes arguments (musl's getc_unlocked). */\n"
          "#define twice(x) ((x) * 2)\n"
          "#define getter(p) (*(p) + 100)\n"
          "static long (twice)(long x) { return x + x + 1; }\n"
          "long (getter)(const long* p) { return *p; }\n"
          "static long ((nested))(long a, long b) { return a * 10 + b; }\n"
          "static long (*picker(int k))(long) { return k ? twice : 0; }\n"
          "static long (old_style)() { return 7; }\n"
          "static long (weights[3]) = { 1, 2, 3 };\n"
          "static long (*(by_pointer))(long) = twice;\n"
          "static long ((*by_two))(long) = twice;\n"
          "long run(long x)\n"
          "{\n"
          "    long r = twice(x) * 1000 + (twice)(x);\n"
          "    r = r * 31 + getter(&x) + (getter)(&x);\n"
          "    r = r * 31 + nested(x, 3) + picker(1)(x) + old_style();\n"
          "    r = r * 31 + weights[x % 3] + (long)sizeof(weights) + by_pointer(x) + by_two(x + 1);\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "a statement expression's if or do under a value the expression around holds in a register",
        .argument = 6,
        .expected = INT64_C(5397886085065105135),
        .source =
          "/* A statement expression's if or do under a value the expression around holds in a register (glibc's assert inside an\n"
          "   expression, a retry loop's value added to a product): the value leaves its register before the branch, on every\n"
          "   path. Each if's shape runs twice, with the arm's call made and then without it, where a spill made in the arm\n"
          "   alone would leave the first run's value in the slot. */\n"
          "static long calls;\n"
          "static long tries;\n"
          "static void note(void) { calls += 1; }\n"
          "static long flaky(long n) { tries += 1; return tries % 3 != 0 ? -1 : n; }\n"
          "static long two(long a, long b) { return a * 31 + b; }\n"
          "static long plus7(long a) { return a + 7; }\n"
          "static long times5(long a) { return a * 5; }\n"
          "static long (*const table[2])(long) = { plus7, times5 };\n"
          "#define check(c) ((void)sizeof((c) ? 1 : 0), __extension__ ({ if (c) ; else note(); }))\n"
          "#define retry(e) ({ __typeof__(e) r_; do { r_ = (e); } while (r_ == -1); r_; })\n"
          "static long sum(long x) { return (x * 3) + ({ if (x > 100) note(); x + 1; }); }\n"
          "static void put(long* p, long x) { *p = (check(x < 100), x + 1); }\n"
          "static void put_at(long* cells, long x) { cells[x & 3] += ({ if (x > 100) note(); else if (x < 0) note(); x + 2; }); }\n"
          "static double sum_double(double d, long x) { return (d * 1.5) + ({ if (x > 100) note(); d + 0.25; }); }\n"
          "static long deep(long x)\n"
          "{\n"
          "    return (x * 3) + ({ long t = 0; if (x > 100) { t = (x + 1) ^ ((x + 2) + ((x + 3) ^ ((x + 4) + ((x + 5) ^ ((x + 6) + ((x + 7) ^ ((x + 8) + ((x + 9) ^ (x + 10))))))))); } t + x; });\n"
          "}\n"
          "static long again(long x) { return (x * 3) + retry(flaky(x)); }\n"
          "static long argument(long x) { return two(x + 1, ({ if (x > 100) note(); x + 1; })); }\n"
          "static long callee(long x) { return table[x & 1](({ if (x > 100) note(); x + 1; })); }\n"
          "static long nested(long x) { return (x * 3) + ({ long u = (x * 5) + ({ if (x > 100) note(); x + 1; }); u; }); }\n"
          "static long looped(long x) { return (x * 3) + ({ long i = 0, t = 0; do { if (i >= 1) t += plus7(i); i += 1; } while (i < 3); x + t; }); }\n"
          "long run(long x)\n"
          "{\n"
          "    long cells[6] = { 0, 0, 0, 0, 0, 0 };\n"
          "    unsigned long h = (unsigned long)sum(x + 200);\n"
          "    h = h * 31 + (unsigned long)sum(x);\n"
          "    put(&cells[0], x + 200);\n"
          "    put(&cells[1], x);\n"
          "    put_at(cells + 2, x + 201);\n"
          "    put_at(cells + 2, x);\n"
          "    double d = sum_double((double)x + 200.5, x + 200);\n"
          "    d = d * 3.0 + sum_double((double)x + 0.5, x);\n"
          "    h = h * 31 + (unsigned long)deep(x + 200);\n"
          "    h = h * 31 + (unsigned long)deep(x);\n"
          "    h = h * 31 + (unsigned long)again(x);\n"
          "    h = h * 31 + (unsigned long)argument(x + 200);\n"
          "    h = h * 31 + (unsigned long)argument(x);\n"
          "    h = h * 31 + (unsigned long)callee(x + 201);\n"
          "    h = h * 31 + (unsigned long)callee(x);\n"
          "    h = h * 31 + (unsigned long)nested(x + 200);\n"
          "    h = h * 31 + (unsigned long)nested(x);\n"
          "    h = h * 31 + (unsigned long)looped(x);\n"
          "    for (int i = 0; i < 6; i++)\n"
          "    {\n"
          "        h = h * 31 + (unsigned long)cells[i];\n"
          "    }\n"
          "    h = h * 31 + (unsigned long)calls;\n"
          "    h = h * 31 + (unsigned long)tries;\n"
          "    h = h * 31 + (unsigned long)(long)(d * 8.0);\n"
          "    return (long)(h >> 1);\n"
          "}\n",
    },
    {
        .name = "sixteen-byte integer and vector results copied through locals",
        .argument = 17,
        .expected = INT64_C(7085469308326502342),
        .source =
          "struct Words { unsigned long a, b; };\n"
          "typedef unsigned long V __attribute__((vector_size(16)));\n"
          "static struct Words words(unsigned long x) { return (struct Words){x+7, 3*x+5}; }\n"
          "static V vector(unsigned long x) { return (V){5*x+1, 7*x+3}; }\n"
          "long run(long x)\n"
          "{\n"
          "    unsigned long sum = 0;\n"
          "    for (unsigned i = 0; i < 33; ++i) {\n"
          "        struct Words p = words((unsigned long)x+i);\n"
          "        V v = vector((unsigned long)x+i);\n"
          "        sum = sum*17 + (p.a ^ p.b) + (v[0] ^ v[1]);\n"
          "    }\n"
          "    return (long)(sum >> 1);\n"
          "}\n",
    },
    {
        .name = "unaligned 63-byte record passed and returned alongside nine floating-point arguments",
        .argument = 17,
        .expected = INT64_C(1708837627029385738),
        .source =
          "struct Row { unsigned char b[63]; };\n"
          "struct Slot { unsigned char before; struct Row row; unsigned char after; };\n"
          "static struct Row pass(double a, double b, double c, double d, double e, double f, double g, double h, double i, struct Row row)\n"
          "{\n"
          "    row.b[31] += (unsigned int)(a + 2*b + 3*c + 4*d + 5*e + 6*f + 7*g + 8*h + 9*i);\n"
          "    return row;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    struct Slot s = { 23, {{ 0 }}, 43 };\n"
          "    struct Slot t = { 67, {{ 0 }}, 89 };\n"
          "    for (unsigned i = 0; i < sizeof(s.row.b); i++) s.row.b[i] = (unsigned char)(x + 3*i);\n"
          "    double v = (double)x;\n"
          "    t.row = pass(v+1, v+2, v+3, v+4, v+5, v+6, v+7, v+8, v+9, s.row);\n"
          "    unsigned long sum = s.before + 3*s.after + 5*t.before + 7*t.after;\n"
          "    for (unsigned i = 0; i < sizeof(s.row.b); i++) sum = 31*sum + 13*s.row.b[i] + t.row.b[i];\n"
          "    return (long)(sum >> 1);\n"
          "}\n",
    },
    {
        .name = "fixed registers evicted in a row: a 128-bit multiplication, a record's copy and a clear under values waiting in registers",
        .argument = 7,
        .expected = INT64_C(6055109500614049361),
        .source =
          "/* Fixed registers evicted in a row (a 128-bit multiplication's rax and rdx, a record copy's rdi, rsi and rcx, a\n"
          "   clear's rdi, rcx and rax): a value moved out of one must not go into one evicted a moment before, which the\n"
          "   operation then overwrites. */\n"
          "struct Big { long a; long pad[30]; long z; };\n"
          "static long h5(long a, long b, long c, long d, long e) { return a + b * 3 + c * 5 + d * 7 + e * 11; }\n"
          "static long h6(long a, long b, long c, long d, long e, long f) { return a + b * 3 + c * 5 + d * 7 + e * 11 + f * 13; }\n"
          "static long h7(long a, long b, long c, long d, long e, long f, long g) { return a + b * 3 + c * 5 + d * 7 + e * 11 + f * 13 + g * 17; }\n"
          "long run(long x)\n"
          "{\n"
          "    long y = x * 3 + 1;\n"
          "    long d = y + 4;\n"
          "    __int128 big = (__int128)x * y;\n"
          "    unsigned __int128 ubig = (unsigned __int128)(unsigned long)x * 5u;\n"
          "    struct Big one = { x, { 1, 2, 3 }, y };\n"
          "    struct Big two = { y, { 4, 5, 6 }, x };\n"
          "    struct Big three;\n"
          "    struct Big* pt = &three;\n"
          "    struct Big* pu = &two;\n"
          "    __int128 other = big + 7;\n"
          "    __int128* pa = &big;\n"
          "    __int128* pb = &other;\n"
          "    /* Each shape is an initializer of its own, so that what waits in registers is its own operands alone. */\n"
          "    /* A remainder waiting in rdx, with rax free. */\n"
          "    const long m1 = (x % d) + (long)(big * 3);\n"
          "    const long m2 = (x % d) + (long)((__int128)x * y);\n"
          "    const long m3 = (x % d) + (long)(ubig * ubig);\n"
          "    const long m4 = (x % d) + (long)(big * big);\n"
          "    /* A 128-bit operand's address in rdx with every register held: the eviction spills it, and its reload must\n"
          "       not take rdx back. */\n"
          "    const long m5 = h6(x + 1, x + 2, x + 3, x + 4, x + 5, (long)(*pa * *pb));\n"
          "    /* A clear of more than 128 bytes with four values waiting in registers, and with six. */\n"
          "    const long m6 = h5(x + 1, x + 2, x + 3, x + 4, ((struct Big){ .a = y }).a);\n"
          "    const long m7 = (x + 1) + ((x + 2) * ((x + 3) + ((x + 4) * ((struct Big){ .z = y }).z)));\n"
          "    const long m8 = h7(x + 1, x + 2, x + 3, x + 4, x + 5, x + 6, ((struct Big){ .a = y }).a);\n"
          "    /* A record copy of more than 64 bytes with six and seven values waiting, and one whose target's address is in\n"
          "       rcx with every other register held. */\n"
          "    const long m9 = h7(x + 1, x + 2, x + 3, x + 4, x + 5, x + 6, (three = two).z);\n"
          "    const long m10 = (x + 1) + ((x + 2) * ((x + 3) + ((x + 4) * ((x + 5) + ((x + 6) * (three = one).a)))));\n"
          "    const long m11 = (x + 1) + ((x + 2) * ((x + 3) + ((x + 4) * ((x + 5) + ((x + 6) * ((x + 7) + (three = two).a))))));\n"
          "    const long m12 = h5(x + 1, x + 2, x + 3, x + 4, (*pt = *pu).z);\n"
          "    const long all[12] = { m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12 };\n"
          "    unsigned long h = 0;\n"
          "    for (int i = 0; i < 12; i++)\n"
          "    {\n"
          "        h = h * 31 + (unsigned long)all[i];\n"
          "    }\n"
          "    return (long)(h >> 1);\n"
          "}\n",
    },
    {
        .name = "128-bit comparisons, truth tests, unary - and ~, constants past 64 bits folded and stored",
        .argument = 1,
        .expected = INT64_C(-9223369600353194462),
        .source =
          "/* Constants past 64 bits are exact (a pool entry of two halves): folded, compared, negated, stored in records,\n"
          "   arrays and static tables, and added to members. Comparisons of two 128-bit values read both halves (xor and or\n"
          "   for == and !=, cmp and sbb for the others), a 128-bit truth test ors the halves, and -x and ~x at run time are\n"
          "   0 - x and ~0 ^ x, with a signed 64-bit operand's high half its sign's copies. */\n"
          "typedef __int128 S;\n"
          "typedef unsigned __int128 U;\n"
          "struct W { U u; S s; long l; };\n"
          "static const U table[3] = { (U)1 << 64, ((U)1 << 64) - 1, ((U)3 << 100) + 5 };\n"
          "#define CMP(a, b, c, d) (((a) == (b)) + ((a) != (b)) * 2 + ((a) < (b)) * 4 + ((a) <= (b)) * 8 + ((a) > (b)) * 16 + ((a) >= (b)) * 32 + ((c) < (d)) * 64 + ((c) <= (d)) * 128 + ((c) > (d)) * 256 + ((c) >= (d)) * 512 + ((c) == (d)) * 1024)\n"
          "long run(long x)\n"
          "{\n"
          "    volatile U va = ((U)x << 64) | 7;\n"
          "    volatile S vs = (S)0 - (((S)x << 70) + 3);\n"
          "    U a = va;\n"
          "    S s = vs;\n"
          "    long r = 0;\n"
          "    r += (a == ((U)x << 64 | 7)) + (a != 7) * 2 + (a < ((U)1 << 66)) * 4 + (a >= (U)9) * 8 + (((U)1 << 65) > a) * 16 + (a <= ((U)2 << 64)) * 32;\n"
          "    r += (s < 0) * 64 + (s > (S)0 - ((S)1 << 100)) * 128 + (s <= (S)-3) * 256 + (s >= ((S)1 << 90)) * 512 + (s != 0) * 1024 + ((S)5 > s) * 2048;\n"
          "    r += (s < (S)a) * 4096 + ((U)s > a) * 8192;\n"
          "    if (a) { r += 16384; }\n"
          "    if (!s) { r += 1; }\n"
          "    r += (a && s) * 32768 + (!a || s) * 65536;\n"
          "    _Bool t = a, f = (U)0 * a;\n"
          "    r += t * 131072 + f;\n"
          "    U k = a;\n"
          "    int n = 0;\n"
          "    while (k) { k >>= 9; n++; }\n"
          "    r += n * 262144;\n"
          "    r += (s ? 3 : 5) * 1048576;\n"
          "    U big = ((U)0xabcdef << 80) + ((U)0x1234 << 64) + 0x5678;\n"
          "    U m = big * 3 - ((U)1 << 127);\n"
          "    S neg = (S)0 - ((S)0x77 << 100);\n"
          "    r += (long)(big >> 80) + (long)(m >> 64) + (long)(neg >> 100) + (long)(big ^ m) + (long)((big & ((U)0xff << 72)) >> 72) + (long)((big | 1) >> 120);\n"
          "    struct W w = { ((U)1 << 100) + 9, (S)0 - ((S)1 << 99), 3 };\n"
          "    w.u += (U)1 << 66;\n"
          "    w.s -= ((S)1 << 70) + 1;\n"
          "    w.u ^= (U)5 << 80;\n"
          "    r += (long)(w.u >> 66) + (long)(w.s >> 70) + w.l + (long)(table[(x & 1) + 1] >> 64) + (long)table[x & 1];\n"
          "    r += CMP(a, (U)x << 64, s, -((S)1 << 70)) * 3 + CMP((U)1 << 64, a, (S)x, s) * 5 + CMP(~a, -a, -(S)a, ~s) * 7;\n"
          "    r += (long)(-((U)3 << 70) >> 64) + (long)(~((S)5 << 66) >> 64) + (long)(+((U)1 << 65) >> 64) + !((U)1 << 100) * 9 + !(U)0;\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "static addresses whose offsets pass 32 bits: 64-bit relocation addends, wrapping, and their truth",
        .argument = 5,
        .expected = INT64_C(41330),
        .source =
          "/* Static addresses whose offsets pass 32 bits (#3820): clang's evaluator keeps the 64-bit offset, wrapping, and the\n"
          "   relocation adds it; a sum back within 32 bits is an address again, and such an address's truth is 1. */\n"
          "static char bytes[16];\n"
          "static int words[4];\n"
          "char *far_up = bytes + (1ul << 40);\n"
          "char *far_down = bytes - (1ul << 63);\n"
          "char *back = bytes + (1ul << 40) - (1ul << 40) + 3;\n"
          "int *wrapped = words + (1ul << 62) + 1;\n"
          "char *table[] = { bytes + (1ul << 41), bytes + 5, bytes - (1ul << 50) };\n"
          "_Bool truth = (_Bool)(bytes + (1ul << 63));\n"
          "long run(long x)\n"
          "{\n"
          "    long r = (unsigned long)far_up - (unsigned long)bytes == (1ul << 40);\n"
          "    r += ((unsigned long)far_down - (unsigned long)bytes == (1ul << 63)) * 2;\n"
          "    r += (back - bytes) * 4 + (wrapped - words) * 64;\n"
          "    r += ((unsigned long)table[0] - (unsigned long)bytes == (1ul << 41)) * 128 + (table[1] - bytes) * 256;\n"
          "    r += ((unsigned long)bytes - (unsigned long)table[2] == (1ul << 50)) * 4096 + truth * 8192;\n"
          "    return r * 3 + x;\n"
          "}\n",
    },
    {
        .name = "pointer arithmetic with 128-bit integers (#4205): p + i, i + p, p - i, +=, -= and subscripts both ways, of signed and unsigned __int128, which is an index narrowed to 64 bits: the result is the pointer's type and size",
        .argument = 5,
        .expected = INT64_C(4348425432),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long a[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };\n"
          "    int b[2] = { 9, 10 };\n"
          "    long* p = a;\n"
          "    __int128 i = (__int128)x - 4;\n"
          "    unsigned __int128 u = 2;\n"
          "    long r = 0;\n"
          "    p += i;\n"
          "    r += *p;\n"
          "    p -= (__int128)1;\n"
          "    p += u;\n"
          "    r += *p * 10;\n"
          "    r += p[(__int128)1] * 100;\n"
          "    r += *((__int128)2 + p) * 1000;\n"
          "    r += *(p - i) * 10000;\n"
          "    r += ((__int128)1)[p] * 100000;\n"
          "    r += (long)sizeof(p + (__int128)1) * 1000000;\n"
          "    r += ((char*)(b + (__int128)1) - (char*)b) * 10000000;\n"
          "    r += (a + (unsigned __int128)3 - a) * 100000000;\n"
          "    r += (long)sizeof(*(b - (__int128)0)) * 1000000000;\n"
          "    return r;\n"
          "}\n",
        .loud = true,
    },
    {
        .name = "constant conditionals (#4206): both arms' usual arithmetic conversions where the condition picks one, in sizeof, comparisons, enumerators, an array's size and a static initializer, and a record's member through one",
        .argument = 5,
        .expected = INT64_C(82581148),
        .source =
          "enum { E = (1 ? -1 : 0ul) > 0, F = (1 ? -1 : 0u) < 0, G = (0 ? 0u : -1) > 0 };\n"
          "static long s = (1 ? -1 : (unsigned __int128)0) < 0;\n"
          "static char sized[(0 ? 0 : -1) > 0u ? 3 : 5];\n"
          "struct S\n"
          "{\n"
          "    long m;\n"
          "};\n"
          "long run(long x)\n"
          "{\n"
          "    struct S one = { x };\n"
          "    struct S two = { 2 };\n"
          "    long r = (long)sizeof(1 ? 1 : (__int128)0);\n"
          "    r += ((1 ? -1 : (unsigned __int128)0) < 0) * 2;\n"
          "    r += ((0 ? (unsigned __int128)0 : -1) > 0) * 4;\n"
          "    r += (long)sizeof(0 ? (__int128)x : 1) * 8;\n"
          "    r += ((1 ? -x : (unsigned __int128)0) > 0) * 1000;\n"
          "    r += (long)sizeof(1 ? x : (unsigned char)0) * 10000;\n"
          "    r += (1 ? one : two).m * 100000;\n"
          "    r += (0 ? one : two).m * 1000000;\n"
          "    r += (E + F * 2 + G * 4 + s * 8 + (long)sizeof sized) * 10000000;\n"
          "    return r;\n"
          "}\n",
        .loud = true,
    },
    {
        .name = "hints (#4207): __builtin_assume's operand read without its code, its effects and calls dropped under -w and a pure call's kept out; __builtin_expect's second argument read so too, with a pure call, and one __builtin_expect in another's first argument",
        .argument = 5,
        .expected = INT64_C(557561510),
        .source =
          "static long calls;\n"
          "static long bump(long v)\n"
          "{\n"
          "    calls += 1;\n"
          "    return v;\n"
          "}\n"
          "__attribute__((pure)) static long half(long v)\n"
          "{\n"
          "    return v / 2;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long i = x;\n"
          "    long r = 0;\n"
          "    __builtin_assume(++i > 0);\n"
          "    __builtin_assume(bump(i) > 0);\n"
          "    __builtin_assume(half(x) >= 0);\n"
          "    __builtin_assume(i > 0 && x > 0);\n"
          "    __builtin_assume((i = 0) == 0);\n"
          "    r += __builtin_expect(x > 3, 1) ? 10 : 20;\n"
          "    r += __builtin_expect(x * 3, x + 1) * 100;\n"
          "    r += __builtin_expect(__builtin_expect(x, 1) + 1, 0) * 10000;\n"
          "    r += x * (x + (__builtin_assume(x != 7), x * 2)) * 100000;\n"
          "    r += __builtin_expect(x, half(x)) * 10000000;\n"
          "    return r + i * 100000000 + calls * 1000000000;\n"
          "}\n",
    },
    {
        .name = "__builtin_isnan of a float, a double and a long double: glibc's isnan",
        .argument = 7,
        .expected = INT64_C(32052715),
        .source =
          "/* glibc's isnan: __builtin_isnan of a float, a double and a long double (one name for the three), as a condition, as a value, negated, in\n"
          "   && and ?:, and under values waiting in registers. The NaN is made at run time. */\n"
          "static long count_nan(const double* values, long n)\n"
          "{\n"
          "    long total = 0;\n"
          "    for (long i = 0; i < n; i++)\n"
          "    {\n"
          "        if (__builtin_isnan(values[i]))\n"
          "        {\n"
          "            total += 1;\n"
          "        }\n"
          "    }\n"
          "    return total;\n"
          "}\n"
          "static int is_nan_long_double(long double v) { return __builtin_isnan(v); }\n"
          "static int is_nan_float(float v) { return __builtin_isnan(v) ? 7 : 3; }\n"
          "long run(long x)\n"
          "{\n"
          "    double zero = (double)(x - x);\n"
          "    double nan = zero / zero;\n"
          "    double inf = (double)x / zero;\n"
          "    float nanf = (float)nan;\n"
          "    long double nanl = (long double)zero / (long double)zero;\n"
          "    double values[6] = { 1.5, nan, inf, -nan, (double)x, inf - inf };\n"
          "    long r = count_nan(values, 6);\n"
          "    r = r * 10 + __builtin_isnan(nan) + __builtin_isnan(inf) * 2 + __builtin_isnan((double)x * 0.5) * 4;\n"
          "    r = r * 10 + is_nan_float(nanf) + is_nan_float((float)x);\n"
          "    r = r * 10 + is_nan_long_double(nanl) + is_nan_long_double((long double)x) * 2 + __builtin_isnan(nanl * 2.0L) * 4;\n"
          "    r = r * 10 + (!__builtin_isnan(nan)) + (!__builtin_isnan(zero)) * 2;\n"
          "    r = r * 10 + (__builtin_isnan(nan) && x > 3 ? 5 : 1) + (__builtin_isnan(inf) || __builtin_isnan(nanf) ? 2 : 0);\n"
          "    r = r * 10 + ((x * 3) + __builtin_isnan(nan + (double)x)) % 7;\n"
          "    int flag = __builtin_isnan(values[x % 6]);\n"
          "    r = r * 10 + flag + (long)sizeof(__builtin_isnan(nan));\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "a function pointer's parameter that is a function pointer, from two declarations",
        .argument = 5,
        .expected = INT64_C(9),
        .source =
          "typedef struct Api\n"
          "{\n"
          "    long (*bind)(long, void (*)(void*), const int);\n"
          "} Api;\n"
          "static long bind_one(long x, void (*destroy)(void*), int n)\n"
          "{\n"
          "    return x + (destroy != 0) + n;\n"
          "}\n"
          "static void drop(void* p)\n"
          "{\n"
          "    (void)p;\n"
          "}\n"
          "static const Api api = { bind_one };\n"
          "long run(long x)\n"
          "{\n"
          "    long (*bind)(long, void (*)(void*), int) = bind_one;\n"
          "    return api.bind(x, drop, 3) + bind(0, 0, 3) - 3;\n"
          "}\n",
    },
    {
        .name = "type names of function pointers and arrays in enumerators and bounds",
        .argument = 5,
        .expected = INT64_C(5756),
        .source =
          "enum { A = sizeof(int (*)(int, long, const char*, ...)), B = _Alignof(int (*)(void)), C = sizeof(int (*)()) };\n"
          "enum { D = sizeof(unsigned long long[2][3]), E = sizeof(int (*)[4]), F = sizeof(char (*)) };\n"
          "int sized[sizeof(int (*)(int, ...))];\n"
          "int marked[] = { [sizeof(short[3])] = 7 };\n"
          "long run(long x)\n"
          "{\n"
          "    return x + A * 10 + B * 100 + C * 1 + D * 100 + E + F * 2 + (long)sizeof sized + marked[6] + (long)sizeof marked * 0;\n"
          "}\n",
    },
    {
        .name = "a C99 inline definition, compiled under a symbol of its own that nothing calls",
        .argument = 6,
        .expected = INT64_C(42),
        .source =
          "inline long scaled(long x)\n"
          "{\n"
          "    static const long factor = 3;\n"
          "    return x * factor;\n"
          "}\n"
          "inline long scaled(long x);\n"
          "static inline long twice(long x)\n"
          "{\n"
          "    return x * 2;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long scaled(long);\n"
          "    return twice(x) * 3 + x;\n"
          "}\n",
    },
    {
        .name = "enums declared before their definitions, through typedefs",
        .argument = 5,
        .expected = INT64_C(1412),
        .source =
          "typedef enum Kind Kind;\n"
          "typedef const enum Sign Sign;\n"
          "enum Kind { KIND_A, KIND_B, KIND_C };\n"
          "enum Sign { SIGN_NEGATIVE = -2, SIGN_ZERO, SIGN_POSITIVE };\n"
          "static Kind table[3] = { KIND_C, KIND_A, KIND_B };\n"
          "static long classify(Kind kind, Sign sign)\n"
          "{\n"
          "    return (long)kind * 10 + (sign < SIGN_ZERO ? 1 : 2) + (long)sizeof(Kind) * 100;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    Sign sign = x < 0 ? SIGN_NEGATIVE : SIGN_POSITIVE;\n"
          "    enum Kind k = table[x % 3];\n"
          "    return classify(k, sign) + (long)(Kind)(x % 2) * 1000;\n"
          "}\n",
    },
    {
        .name = "packed members, a packed record's anonymous member and a record packed after its body",
        .argument = 5,
        .expected = INT64_C(121208290),
        .source =
          "struct Member { char c; int i __attribute__((packed)); char d; short h __attribute__((packed, aligned(2))); };\n"
          "struct __attribute__((packed)) Whole { char c; int i; struct { short s; }; };\n"
          "struct Late { int a; long long b; } __attribute__((packed));\n"
          "static struct Whole whole = { .i = 40, .s = 2 };\n"
          "long run(long x)\n"
          "{\n"
          "    struct Member m = { 1, (int)x * 3, 5, (short)(x - 7) };\n"
          "    struct Late late = { .b = x };\n"
          "    m.i += (int)x;\n"
          "    whole.c = (char)x;\n"
          "    long r = (long)sizeof(struct Member) * 1000 + (long)_Alignof(struct Member) * 100000 + m.i * 10 + m.c + m.d + m.h;\n"
          "    r += whole.i + whole.s * 3 + whole.c + (long)((char*)&whole.i - (char*)&whole) * 1000000 + late.b * 7 + (long)sizeof late * 10000000;\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "designated members through anonymous records and out-of-order nested designators (#4387)",
        .argument = 3,
        .expected = INT64_C(103),
        .source =
          "struct Inner\n"
          "{\n"
          "    int a;\n"
          "    int b;\n"
          "};\n"
          "\n"
          "struct Outer\n"
          "{\n"
          "    int first;\n"
          "    union\n"
          "    {\n"
          "        struct\n"
          "        {\n"
          "            int x;\n"
          "            int y;\n"
          "        };\n"
          "        struct Inner in;\n"
          "    };\n"
          "    struct\n"
          "    {\n"
          "        int p;\n"
          "        struct\n"
          "        {\n"
          "            int q;\n"
          "            long r;\n"
          "        } deep;\n"
          "    } named;\n"
          "    struct\n"
          "    {\n"
          "        int m;\n"
          "        union\n"
          "        {\n"
          "            int u1;\n"
          "            long u2;\n"
          "        };\n"
          "    };\n"
          "    int last;\n"
          "};\n"
          "\n"
          "struct Many\n"
          "{\n"
          "    int m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15;\n"
          "    int m16, m17, m18, m19, m20, m21, m22, m23, m24;\n"
          "};\n"
          "\n"
          "static struct Outer table[] =\n"
          "{\n"
          "    { .last = 5, .first = 1, .y = 3, .x = 2 },\n"
          "    { .named.deep.r = 7, .named.p = 4, .in.b = 9, .first = 0, .m = 6, .u2 = 8, .named.deep.q = 2 },\n"
          "    { .u1 = 11, .m = 10, .last = 12 },\n"
          "    { .named = { .p = 22, .deep = { .q = 23, .r = 24 } }, .in.a = 25 },\n"
          "};\n"
          "\n"
          "static struct Many many[] =\n"
          "{\n"
          "    { .m24 = 1, .m0 = 2, .m12 = 3, .m7 = 4, .m20 = 5 },\n"
          "    { .m3 = 6, .m4 = 7, .m5 = 8, .m6 = 9, .m13 = 10 },\n"
          "};\n"
          "\n"
          "long run(long x)\n"
          "{\n"
          "    long bad = 0;\n"
          "    long sum = 0;\n"
          "    if (table[0].first != 1 || table[0].y != 3 || table[0].x != 2 || table[0].last != 5) { bad += 1; }\n"
          "    if (table[1].named.deep.r != 7 || table[1].named.p != 4 || table[1].in.b != 9 || table[1].first != 0) { bad += 1; }\n"
          "    if (table[1].m != 6 || table[1].u2 != 8 || table[1].named.deep.q != 2) { bad += 1; }\n"
          "    if (table[2].u1 != 11 || table[2].m != 10 || table[2].last != 12) { bad += 1; }\n"
          "    if (table[3].in.a != 25 || table[3].named.p != 22 || table[3].named.deep.q != 23 || table[3].named.deep.r != 24) { bad += 1; }\n"
          "    if (many[0].m24 != 1 || many[0].m0 != 2 || many[0].m12 != 3 || many[0].m7 != 4 || many[0].m20 != 5 || many[0].m1 != 0) { bad += 1; }\n"
          "    if (many[1].m3 != 6 || many[1].m4 != 7 || many[1].m5 != 8 || many[1].m6 != 9 || many[1].m13 != 10 || many[1].m24 != 0) { bad += 1; }\n"
          "    for (int i = 0; i < 4; i += 1)\n"
          "    {\n"
          "        sum += table[i].first + table[i].last + table[i].named.p + table[i].named.deep.q + table[i].named.deep.r;\n"
          "    }\n"
          "    return bad * 1000000 + sum + x;\n"
          "}\n"
    },
    {
        .name = "packed bit-fields whose units would pass their records' ends, read and written in the records' bytes",
        .argument = 6,
        .expected = INT64_C(125764439),
        .source =
          "#pragma pack(push, 1)\n"
          "struct S { unsigned char c : 7; unsigned v : 32; };\n"
          "struct T { unsigned char k : 4; int w : 19; };\n"
          "#pragma pack(pop)\n"
          "struct __attribute__((packed)) U { unsigned char k : 4; unsigned long long x : 44; };\n"
          "static struct U table[2] = { { 3, 0x123456789abULL }, { 9, 5 } };\n"
          "long run(long x)\n"
          "{\n"
          "    struct S s = { 0 };\n"
          "    struct T t[2] = { { 1, -5 }, { 2, 70000 } };\n"
          "    s.v = (unsigned)x * 0x10001u;\n"
          "    s.c = 100;\n"
          "    t[1].w -= (int)x;\n"
          "    table[1].x += (unsigned long long)x * 0x100000001ULL;\n"
          "    return (long)s.v + s.c + t[0].w * 3 + t[1].w + t[1].k + (long)(table[0].x % 1009) + (long)(table[1].x % 1013) + table[1].k + (long)sizeof(struct S) * 1000000 + (long)sizeof(struct T) * 100000 + (long)sizeof table * 10000000;\n"
          "}\n",
    },
    {
        .name = "packed members' addresses as plain pointers, under -w (no packed views: tape_cc_packed_view)",
        .argument = 3,
        .expected = INT64_C(5572),
        .source =
          "struct __attribute__((packed)) Header { char tag; unsigned check_sum; long base; };\n"
          "struct Late { int a; int b; } __attribute__((packed));\n"
          "struct Member { char c; long v __attribute__((packed)); };\n"
          "static struct Header header = { 1, 2, 3 };\n"
          "static long sum(const unsigned* check, const long* base)\n"
          "{\n"
          "    return (long)*check * 10 + *base;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    struct Late late = { 4, 5 };\n"
          "    struct Member member = { 6, 7 };\n"
          "    unsigned* check_sum = &header.check_sum;\n"
          "    long* base = &header.base;\n"
          "    int* b = &late.b;\n"
          "    long* v = &member.v;\n"
          "    *check_sum += (unsigned)x;\n"
          "    *b *= (int)x;\n"
          "    *v -= x;\n"
          "    return sum(check_sum, base) + *b * 100 + *v * 1000 + late.b + member.v;\n"
          "}\n",
    },
    {
        // The compiles are -w's (tape_test_compile): the three warnings below are off, and the unit stays. And a
        // vector's typedefs are one type: __m128i and __m128i_u, by other names.
        .name = "what -w turns off, and one vector type under two typedefs",
        .argument = 5,
        .expected = INT64_C(54),
        .source =
          "typedef long long v2 __attribute__((vector_size(16)));\n"
          "typedef long long v2u __attribute__((vector_size(16), aligned(1)));\n"
          "typedef v2u (*loader)(const v2u*);\n"
          "static long sum(const v2u* p)\n"
          "{\n"
          "    return (*p)[0] + (*p)[1];\n"
          "}\n"
          "static v2u load(const v2u* p)\n"
          "{\n"
          "    return *p;\n"
          "}\n"
          "static v2 twice(const v2* p)\n"
          "{\n"
          "    return *p + *p;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    v2 a = { x, 3 };\n"
          "    v2u b = { 7, x };\n"
          "    const v2* pa = &a;\n"
          "    const v2u* pb = pa;\n"
          "    loader f = load;\n"
          "    v2 (*g)(const v2u*) = twice;\n"
          "    long r = sum(&a) + sum(pb) + f(&a)[1] + g(&b)[0];\n"
          "    x;\n"
          "    (x, r += 1);\n"
          "    r += (x == x) * 10;\n"
          "    r += ({ x; r, x + 2; });\n"
          "    for (long i = 0; i < 3; i, i += 1)\n"
          "    {\n"
          "        r + i;\n"
          "        r += i == i;\n"
          "    }\n"
          "    return r;\n"
          "}\n",
    },
    {
        // Static tables whose entries are one token each (tape_cc_constant_token): integer constants, numbers with a
        // suffix or past an int, enumerators, into bit-fields of units of 1, 2, 3 and 4 bytes at their widths' edges,
        // into integers, a double, a float and a pointer; rows in braces, a row written flat, designators, a last entry
        // without a comma. One row is of entries that are not one token (an operator after the first, parentheses, an
        // array's name), which the expression's engine still reads; and the last row's 0 for a pointer comes after a
        // negated entry, whose shape it must not take (a 0 an operation made is no null pointer constant to clang).
        .name = "static tables of one-token entries in bit-fields",
        .argument = 1,
        .expected = INT64_C(1491696336),
        .source =
          "enum Kind { KIND_NONE, KIND_A, KIND_B = 5, KIND_WIDE = 0x12345, KIND_LAST = 15 };\n"
          "typedef struct Row Row;\n"
          "struct Row\n"
          "{\n"
          "    unsigned kind : 4;\n"
          "    unsigned small : 3;\n"
          "    unsigned wide : 20;\n"
          "    unsigned flag : 1;\n"
          "    signed int balance : 5;\n"
          "    unsigned short pair : 9;\n"
          "    unsigned char tiny : 2;\n"
          "    unsigned char nibble : 4;\n"
          "    unsigned full;\n"
          "    unsigned long long huge;\n"
          "    double scale;\n"
          "    float ratio;\n"
          "    const char* name;\n"
          "    unsigned char bytes[3];\n"
          "    struct { unsigned char x : 3; unsigned char y : 5; } inner;\n"
          "};\n"
          "#pragma pack(1)\n"
          "typedef struct Packed Packed;\n"
          "struct Packed\n"
          "{\n"
          "    unsigned a : 5;\n"
          "    unsigned b : 11;\n"
          "    unsigned c : 7;\n"
          "    unsigned char after;\n"
          "};\n"
          "#pragma pack()\n"
          "static const char label[] = \"label\";\n"
          "static const Row rows[] = {\n"
          "    { KIND_A, 3, 0x12345, 1, 7, 300, 1, 9, 0x80000000, 4294967296, 1.5, 2.5f, 0, { 1, 2, 3 }, { 5, 17 } },\n"
          "    { KIND_B, 1u, KIND_WIDE, 0, -4, 0x1ff, 2, KIND_LAST, 7u, 5l, 2, 3, \"two\", 4, 5, 6, 7, 31 },\n"
          "    { .small = KIND_A, .wide = 0xfffff, .balance = 15, .full = KIND_WIDE, .inner = { KIND_A, KIND_B } },\n"
          "    { KIND_NONE },\n"
          "    { KIND_A + 1, 1 + 2, 2u * 3, KIND_A == 1, KIND_NONE - 2, KIND_B | 8, (1), (KIND_A), 9, 10, 11, 12, label, { KIND_B }, { 1 } },\n"
          "    { KIND_LAST, 7, 1048575, 1, -16, 511, 3, 15, 4294967295u, 18446744073709551615ull, 1e3, 1, 0, { 255, 0, 128 }, { 7, KIND_LAST } }\n"
          "};\n"
          "static const Packed packed[] = { { 31, 2047, 127, 255 }, { KIND_A, KIND_B, KIND_LAST, 1 }, { 1u, 2u, 3u, KIND_B } };\n"
          "static Row one = { KIND_B, KIND_A };\n"
          "long run(long x)\n"
          "{\n"
          "    unsigned long r = (unsigned long)x + sizeof(Row) * 1000 + sizeof(Packed);\n"
          "    for (unsigned i = 0; i < sizeof(rows) / sizeof(rows[0]); i += 1)\n"
          "    {\n"
          "        const Row* const row = &rows[i];\n"
          "        r = r * 3 + row->kind + row->small * 2 + row->wide * 3 + row->flag * 5 + (unsigned long)(row->balance + 16) * 7 + row->pair * 11 + row->tiny * 13 + row->nibble * 17;\n"
          "        r = r * 3 + (row->full >> 3) + (unsigned long)(row->huge >> 7) + (unsigned long)(row->scale * 4) + (unsigned long)(row->ratio * 8) + (unsigned long)(row->name != 0 ? row->name[1] : 1);\n"
          "        r = r * 3 + row->bytes[0] + row->bytes[1] * 2 + row->bytes[2] * 3 + row->inner.x * 5 + row->inner.y * 7;\n"
          "    }\n"
          "    for (unsigned i = 0; i < sizeof(packed) / sizeof(packed[0]); i += 1)\n"
          "    {\n"
          "        r = r * 3 + packed[i].a + packed[i].b * 2 + packed[i].c * 3 + packed[i].after * 5;\n"
          "    }\n"
          "    one.kind += 1;\n"
          "    return (long)((r + one.kind * 100 + one.small) % 2147483629ul);\n"
          "}\n",
    },
    {
        // Function-like macros used in an #if's line, in another's body and as another's argument; a body that names a
        // macro defined after it; one defined twice the same, one undefined and defined again, one put away and given
        // back (push_macro, pop_macro); one asked of #ifdef; one of no parameters; a line spliced three times; and two
        // never used, one with a number the front doesn't take. Defined here, they are read at once; tape_test_lazy
        // defines them in system headers, where they are read where first used (#3743), and must give the same 176.
        .name = "function-like macros read where they are first used",
        .argument = 5,
        .expected = INT64_C(176),
        .source =
          "#define ADD(a, b) ((a) + (b))\n"
          "#define TWICE(x) ADD(x, x)\n"
          "#define UNUSED_ONE(x) ((x) * 1.2.3e)\n"
          "#define UNUSED_TWO(p, q) (p ## q)\n"
          "#define SPLICED(a, \\\n"
          "                b) \\\n"
          "    ((a) * \\\n"
          "     (b))\n"
          "#define LATER(x) (x + LATE_CONSTANT)\n"
          "#define LATE_CONSTANT 100\n"
          "#define SAME(x) (x - 1)\n"
          "#define SAME(x) (x - 1)\n"
          "#define GONE(x) (x)\n"
          "#undef GONE\n"
          "#define GONE(x) (x * 7)\n"
          "#define NONE() 9\n"
          "#pragma push_macro(\"ADD\")\n"
          "#undef ADD\n"
          "#define ADD(a, b) ((a) - (b))\n"
          "static long sub_result(long v)\n"
          "{\n"
          "    return ADD(v, 3);\n"
          "}\n"
          "#pragma pop_macro(\"ADD\")\n"
          "#if TWICE(2) == 4\n"
          "#define CHECK 1\n"
          "#else\n"
          "#define CHECK 0\n"
          "#endif\n"
          "#ifdef UNUSED_ONE\n"
          "#define DEFINED 10\n"
          "#endif\n"
          "#define APPLY(f, x) f(x)\n"
          "long run(long v)\n"
          "{\n"
          "    return TWICE(v) + SPLICED(v, 3) + LATER(1) + SAME(5) + GONE(2) + sub_result(v) + CHECK + DEFINED + ADD(1, 2) + NONE() + APPLY(GONE, 1);\n"
          "}\n",
    },
    {
        // Packed rows of nine bytes, eight of them: a bit-field's unit of 2 or 4 bytes lies at every byte of an 8-byte
        // word in turn, and some cross into the next word (#3743): every field's value must be what it was given.
        .name = "packed static rows whose bit-fields' units cross 8-byte words",
        .argument = 3,
        .expected = INT64_C(-5418556402711502845),
        .source =
          "struct __attribute__((packed)) Two { unsigned char pad[7]; unsigned short f : 16; };\n"
          "struct __attribute__((packed)) Four { unsigned char pad[5]; unsigned int g : 32; };\n"
          "struct __attribute__((packed)) Mixed { unsigned char a; unsigned short b : 12; unsigned short c : 4; unsigned int d : 20; unsigned int e : 12; unsigned char z; };\n"
          "static const struct Two twos[8] = { { { 1 }, 0x1234 }, { { 2 }, 0x2345 }, { { 3 }, 0x3456 }, { { 4 }, 0x4567 }, { { 5 }, 0x5678 }, { { 6 }, 0x6789 }, { { 7 }, 0x789a }, { { 8 }, 0xfedc } };\n"
          "static const struct Four fours[8] = { { { 1 }, 0x12345678u }, { { 2 }, 0x23456789u }, { { 3 }, 0x3456789au }, { { 4 }, 0x456789abu }, { { 5 }, 0x56789abcu }, { { 6 }, 0x6789abcdu }, { { 7 }, 0x789abcdeu }, { { 8 }, 0xfedcba98u } };\n"
          "static const struct Mixed mixed[8] = { { 1, 0xabc, 0xd, 0xfedcb, 0xa98, 2 }, { 3, 0x123, 0x4, 0x56789, 0xabc, 4 }, { 5, 0xfff, 0xf, 0xfffff, 0xfff, 6 }, { 7, 0x001, 0x1, 0x00001, 0x001, 8 },\n"
          "                                     { 9, 0x800, 0x8, 0x80000, 0x800, 10 }, { 11, 0x7ff, 0x7, 0x7ffff, 0x7ff, 12 }, { 13, 0x555, 0xa, 0xaaaaa, 0x555, 14 }, { 15, 0x0f0, 0x3, 0x0f0f0, 0xf0f, 16 } };\n"
          "long run(long x)\n"
          "{\n"
          "    long sum = x;\n"
          "    for (int i = 0; i < 8; i += 1)\n"
          "    {\n"
          "        sum = sum * 31 + twos[i].f + twos[i].pad[0];\n"
          "        sum = sum * 31 + (long)fours[i].g + fours[i].pad[0];\n"
          "        sum = sum * 31 + mixed[i].a + mixed[i].b + mixed[i].c + mixed[i].d + mixed[i].e + mixed[i].z;\n"
          "    }\n"
          "    return sum;\n"
          "}\n",
    },
    {
        .name = "enums' own types, compatible with their integer types (pointers, _Generic) and named again by typedefs",
        .argument = 5,
        .expected = INT64_C(411114),
        .source =
          "enum Mode { MODE_A, MODE_B = 4 };\n"
          "typedef enum Mode Mode;\n"
          "typedef enum Mode Mode;\n"
          "enum Sign { SIGN_LOW = -1, SIGN_HIGH = 1 };\n"
          "static unsigned take(unsigned* p)\n"
          "{\n"
          "    return *p;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    Mode m = (x & 1) ? MODE_B : MODE_A;\n"
          "    enum Mode* pm = &m;\n"
          "    unsigned* pu = pm;\n"
          "    enum Sign s = x > 3 ? SIGN_HIGH : SIGN_LOW;\n"
          "    int* ps = &s;\n"
          "    long g = _Generic(m, unsigned: 10, default: 20) + _Generic(MODE_B, int: 100, default: 200) + _Generic(s, int: 1000, default: 2000);\n"
          "    return take(pu) + g + *ps * 10000 + (long)sizeof(Mode) * 100000;\n"
          "}\n",
    },
    {
        .name = "values clang is quiet on: parenthesized commas read, pointers compared with null, void* and their own type, pointers cast to wide integers and _Bool, a statement expression's value",
        .argument = 6,
        .expected = INT64_C(5103201702),
        .source =
          "struct Pair { int a; long b; };\n"
          "static int counter;\n"
          "static int bump(void)\n"
          "{\n"
          "    counter += 1;\n"
          "    return counter;\n"
          "}\n"
          "static long pick(const char* s, const char* t)\n"
          "{\n"
          "    return s == t ? 1 : (s < t ? 2 : 3);\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long table[4] = { 3, 5, 7, 11 };\n"
          "    struct Pair pair = { 2, 40 };\n"
          "    int value = (int)x;\n"
          "    long* cursor = table;\n"
          "    void* opaque = cursor;\n"
          "    static const char text[] = \"ab\";\n"
          "    long r = (bump(), value) + (bump(), table)[1];\n"
          "    r += (long)((void)0, pair.b);\n"
          "    r = r * 10 + (cursor == 0) + (cursor != opaque) * 2 + (opaque == (void*)0) * 4;\n"
          "    r = r * 10 + (cursor < table + 2) + (cursor + 3 >= table) * 2;\n"
          "    r = r * 10 + pick(text, &text[1]);\n"
          "    r = r * 100 + (long)(unsigned long)cursor % 8 + (long)(_Bool)cursor;\n"
          "    r = r * 10 + ({ int t = value; t + 1; });\n"
          "    r = r * 100 + counter;\n"
          "    return r;\n"
          "}\n",
    },
    {
        .name = "enums the full pipeline is silent on: one enum's comparisons, whole switches, enums' bit-fields read, stored and switched on, an int cast's switch",
        .argument = 5,
        .expected = INT64_C(1214704391),
        .source =
          "enum Kind { KIND_A, KIND_B, KIND_C = 7 };\n"
          "enum Sign { SIGN_NEG = -1, SIGN_POS = 1 };\n"
          "typedef enum { SHAPE_ROUND, SHAPE_SQUARE } Shape;\n"
          "enum { LOOSE_ONE = 1, LOOSE_TWO };\n"
          "struct Item { enum Kind kind : 4; enum Sign sign : 2; Shape shape : 1; unsigned rest : 25; };\n"
          "static long weigh(enum Kind k)\n"
          "{\n"
          "    switch (k)\n"
          "    {\n"
          "        case KIND_A: return 1;\n"
          "        case KIND_B: return 20;\n"
          "        case KIND_C: return 300;\n"
          "    }\n"
          "    return 0;\n"
          "}\n"
          "static Shape flip(Shape s)\n"
          "{\n"
          "    return s == SHAPE_ROUND ? SHAPE_SQUARE : SHAPE_ROUND;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    struct Item items[3] = { { KIND_A, SIGN_NEG, SHAPE_ROUND, 5 }, { KIND_B, SIGN_POS, SHAPE_SQUARE, 6 }, { KIND_C, SIGN_NEG, SHAPE_SQUARE, 7 } };\n"
          "    long r = 0;\n"
          "    for (int i = 0; i < 3; i += 1)\n"
          "    {\n"
          "        struct Item* it = &items[(i + x) % 3];\n"
          "        r += weigh(it->kind) * (i + 1);\n"
          "        if (it->kind == KIND_C && it->sign == SIGN_NEG)\n"
          "        {\n"
          "            r += 4000;\n"
          "        }\n"
          "        switch (it->sign)\n"
          "        {\n"
          "            case SIGN_NEG: r += 50000; break;\n"
          "            case SIGN_POS: r += 600000; break;\n"
          "        }\n"
          "        it->shape = flip(it->shape);\n"
          "        r += it->shape == SHAPE_ROUND ? 7000000 : 0;\n"
          "        it->kind = x > 3 ? KIND_B : KIND_A;\n"
          "        r += (long)it->kind * 3 + it->rest;\n"
          "    }\n"
          "    int loose = (int)x == LOOSE_TWO ? LOOSE_ONE : LOOSE_TWO;\n"
          "    enum Kind k = (enum Kind)loose;\n"
          "    switch ((int)k)\n"
          "    {\n"
          "        case 5: r += 100000000; break;\n"
          "        default: r += 200000000; break;\n"
          "    }\n"
          "    Shape s = x & 1 ? SHAPE_SQUARE : SHAPE_ROUND;\n"
          "    switch (s)\n"
          "    {\n"
          "        case SHAPE_ROUND: r += 1; break;\n"
          "        default: r += 2; break;\n"
          "    }\n"
          "    return r + (k == KIND_B) * 10 + (s != SHAPE_ROUND) * 1000000000L;\n"
          "}\n",
    },
    {
        // An enum of 300 sparse values (#4219), some negative, with an alias: a switch with a case for each value
        // and none for the alias, one with a default, and a 64-bit enum's switch. The -Wswitch check sorts them.
        .name = "switches on enums of sparse values that handle each, with an alias, a default and 64-bit values",
        .argument = 5,
        .expected = INT64_C(-99924),
        .loud = true,
        .source =
          "#define T(M, a, b) M(a, b, 0) M(a, b, 1) M(a, b, 2) M(a, b, 3) M(a, b, 4) M(a, b, 5) M(a, b, 6) M(a, b, 7) M(a, b, 8) M(a, b, 9)\n"
          "#define H(M, a) T(M, a, 0) T(M, a, 1) T(M, a, 2) T(M, a, 3) T(M, a, 4) T(M, a, 5) T(M, a, 6) T(M, a, 7) T(M, a, 8) T(M, a, 9)\n"
          "#define V(a, b, c) S##a##b##c = 32 * 1##a##b##c - 40000,\n"
          "#define C(a, b, c) case S##a##b##c:\n"
          "enum Sparse { H(V, 0) H(V, 1) H(V, 2) S_ALIAS = S144 };\n"
          "enum Wide { W_LOW = -0x10000000000L, W_ZERO = 0, W_HIGH = 0x10000000000L, W_TOP = 0x7fffffffffffffffL };\n"
          "static long pick(enum Sparse s)\n"
          "{\n"
          "    switch (s)\n"
          "    {\n"
          "        H(C, 0) H(C, 1) H(C, 2) return (long)s * 3;\n"
          "    }\n"
          "    return -1;\n"
          "}\n"
          "static long some(enum Sparse s)\n"
          "{\n"
          "    switch (s)\n"
          "    {\n"
          "        case S000: return 1;\n"
          "        case S_ALIAS: return 2;\n"
          "        case S299: return 4;\n"
          "        default: return 8;\n"
          "    }\n"
          "}\n"
          "static long wide(enum Wide w)\n"
          "{\n"
          "    switch (w)\n"
          "    {\n"
          "        case W_HIGH: return 16;\n"
          "        case W_LOW: return 32;\n"
          "        case W_TOP: return 64;\n"
          "        case W_ZERO: return 128;\n"
          "    }\n"
          "    return 0;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    long r = 0;\n"
          "    for (long i = 0; i < 300; i += 1)\n"
          "    {\n"
          "        enum Sparse s = (enum Sparse)(32 * (1000 + (i * 7 + x) % 300) - 40000);\n"
          "        r = (r * 31 + pick(s) + some(s)) % 1000003;\n"
          "    }\n"
          "    return r + wide(x & 1 ? W_HIGH : W_LOW) + wide(x & 2 ? W_TOP : W_ZERO);\n"
          "}\n",
    },
    {
        // Names the identifier table must tell apart where its hash once didn't: forty enumerators of 19 bytes with the
        // same first 16 bytes (one home slot before the hash took bytes 16 to 31 too, #3743), and pairs of 32 to 100
        // bytes, each the same but for its last two bytes: within the 32 the hash takes and past them, within the 80
        // the lexer compares itself and past them. Each name is looked up again after its first sight.
        .name = "names that share their first 16, 32 or 64 bytes",
        .argument = 6,
        .expected = INT64_C(-526347358970164328),
        .source =
          "enum Shared\n"
          "{\n"
          "    SHARED_PREFIX_16_00 = 11,\n"
          "    SHARED_PREFIX_16_01 = 48,\n"
          "    SHARED_PREFIX_16_02 = 85,\n"
          "    SHARED_PREFIX_16_03 = 25,\n"
          "    SHARED_PREFIX_16_04 = 62,\n"
          "    SHARED_PREFIX_16_05 = 2,\n"
          "    SHARED_PREFIX_16_06 = 39,\n"
          "    SHARED_PREFIX_16_07 = 76,\n"
          "    SHARED_PREFIX_16_08 = 16,\n"
          "    SHARED_PREFIX_16_09 = 53,\n"
          "    SHARED_PREFIX_16_10 = 90,\n"
          "    SHARED_PREFIX_16_11 = 30,\n"
          "    SHARED_PREFIX_16_12 = 67,\n"
          "    SHARED_PREFIX_16_13 = 7,\n"
          "    SHARED_PREFIX_16_14 = 44,\n"
          "    SHARED_PREFIX_16_15 = 81,\n"
          "    SHARED_PREFIX_16_16 = 21,\n"
          "    SHARED_PREFIX_16_17 = 58,\n"
          "    SHARED_PREFIX_16_18 = 95,\n"
          "    SHARED_PREFIX_16_19 = 35,\n"
          "    SHARED_PREFIX_16_20 = 72,\n"
          "    SHARED_PREFIX_16_21 = 12,\n"
          "    SHARED_PREFIX_16_22 = 49,\n"
          "    SHARED_PREFIX_16_23 = 86,\n"
          "    SHARED_PREFIX_16_24 = 26,\n"
          "    SHARED_PREFIX_16_25 = 63,\n"
          "    SHARED_PREFIX_16_26 = 3,\n"
          "    SHARED_PREFIX_16_27 = 40,\n"
          "    SHARED_PREFIX_16_28 = 77,\n"
          "    SHARED_PREFIX_16_29 = 17,\n"
          "    SHARED_PREFIX_16_30 = 54,\n"
          "    SHARED_PREFIX_16_31 = 91,\n"
          "    SHARED_PREFIX_16_32 = 31,\n"
          "    SHARED_PREFIX_16_33 = 68,\n"
          "    SHARED_PREFIX_16_34 = 8,\n"
          "    SHARED_PREFIX_16_35 = 45,\n"
          "    SHARED_PREFIX_16_36 = 82,\n"
          "    SHARED_PREFIX_16_37 = 22,\n"
          "    SHARED_PREFIX_16_38 = 59,\n"
          "    SHARED_PREFIX_16_39 = 96,\n"
          "};\n"
          "static long a_long_identifier_shared_prefiaa = 7;\n"
          "static long a_long_identifier_shared_prefiab = 20;\n"
          "static long a_long_identifier_shared_prefixaa = 33;\n"
          "static long a_long_identifier_shared_prefixba = 46;\n"
          "static long a_long_identifier_shared_prefix_a_long_identifix1 = 59;\n"
          "static long a_long_identifier_shared_prefix_a_long_identifix2 = 72;\n"
          "static long a_long_identifier_shared_prefix_a_long_identifier_shared_prefiq1 = 85;\n"
          "static long a_long_identifier_shared_prefix_a_long_identifier_shared_prefiq2 = 98;\n"
          "static long a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifz1 = 111;\n"
          "static long a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifz2 = 124;\n"
          "static long a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifim1 = 137;\n"
          "static long a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifim2 = 150;\n"
          "static long a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_k1 = 163;\n"
          "static long a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_k2 = 176;\n"
          "long run(long x)\n"
          "{\n"
          "    unsigned long sum = (unsigned long)x;\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_00 + (x & SHARED_PREFIX_16_00);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_01 + (x & SHARED_PREFIX_16_07);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_02 + (x & SHARED_PREFIX_16_14);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_03 + (x & SHARED_PREFIX_16_21);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_04 + (x & SHARED_PREFIX_16_28);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_05 + (x & SHARED_PREFIX_16_35);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_06 + (x & SHARED_PREFIX_16_02);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_07 + (x & SHARED_PREFIX_16_09);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_08 + (x & SHARED_PREFIX_16_16);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_09 + (x & SHARED_PREFIX_16_23);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_10 + (x & SHARED_PREFIX_16_30);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_11 + (x & SHARED_PREFIX_16_37);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_12 + (x & SHARED_PREFIX_16_04);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_13 + (x & SHARED_PREFIX_16_11);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_14 + (x & SHARED_PREFIX_16_18);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_15 + (x & SHARED_PREFIX_16_25);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_16 + (x & SHARED_PREFIX_16_32);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_17 + (x & SHARED_PREFIX_16_39);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_18 + (x & SHARED_PREFIX_16_06);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_19 + (x & SHARED_PREFIX_16_13);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_20 + (x & SHARED_PREFIX_16_20);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_21 + (x & SHARED_PREFIX_16_27);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_22 + (x & SHARED_PREFIX_16_34);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_23 + (x & SHARED_PREFIX_16_01);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_24 + (x & SHARED_PREFIX_16_08);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_25 + (x & SHARED_PREFIX_16_15);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_26 + (x & SHARED_PREFIX_16_22);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_27 + (x & SHARED_PREFIX_16_29);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_28 + (x & SHARED_PREFIX_16_36);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_29 + (x & SHARED_PREFIX_16_03);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_30 + (x & SHARED_PREFIX_16_10);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_31 + (x & SHARED_PREFIX_16_17);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_32 + (x & SHARED_PREFIX_16_24);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_33 + (x & SHARED_PREFIX_16_31);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_34 + (x & SHARED_PREFIX_16_38);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_35 + (x & SHARED_PREFIX_16_05);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_36 + (x & SHARED_PREFIX_16_12);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_37 + (x & SHARED_PREFIX_16_19);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_38 + (x & SHARED_PREFIX_16_26);\n"
          "    sum = sum * 3 + SHARED_PREFIX_16_39 + (x & SHARED_PREFIX_16_33);\n"
          "    sum = sum * 5 + a_long_identifier_shared_prefiaa - a_long_identifier_shared_prefiab / 2;\n"
          "    sum = sum * 5 + a_long_identifier_shared_prefiab - a_long_identifier_shared_prefiaa / 2;\n"
          "    sum = sum * 5 + a_long_identifier_shared_prefixaa - a_long_identifier_shared_prefixba / 2;\n"
          "    sum = sum * 5 + a_long_identifier_shared_prefixba - a_long_identifier_shared_prefixaa / 2;\n"
          "    sum = sum * 5 + a_long_identifier_shared_prefix_a_long_identifix1 - a_long_identifier_shared_prefix_a_long_identifix2 / 2;\n"
          "    sum = sum * 5 + a_long_identifier_shared_prefix_a_long_identifix2 - a_long_identifier_shared_prefix_a_long_identifix1 / 2;\n"
          "    sum = sum * 5 + a_long_identifier_shared_prefix_a_long_identifier_shared_prefiq1 - a_long_identifier_shared_prefix_a_long_identifier_shared_prefiq2 / 2;\n"
          "    sum = sum * 5 + a_long_identifier_shared_prefix_a_long_identifier_shared_prefiq2 - a_long_identifier_shared_prefix_a_long_identifier_shared_prefiq1 / 2;\n"
          "    sum = sum * 5 + a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifz1 - a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifz2 / 2;\n"
          "    sum = sum * 5 + a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifz2 - a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifz1 / 2;\n"
          "    sum = sum * 5 + a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifim1 - a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifim2 / 2;\n"
          "    sum = sum * 5 + a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifim2 - a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifim1 / 2;\n"
          "    sum = sum * 5 + a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_k1 - a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_k2 / 2;\n"
          "    sum = sum * 5 + a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_k2 - a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_long_identifier_shared_prefix_a_k1 / 2;\n"
          "    return (long)sum;\n"
          "}\n",
    },
    {
        // Six thousand enumerators of 26 bytes with the same first 16, pasted by macros: the identifier table grows
        // while they are made (#3743), and sixty of them, made before it grew and after, must be found where the grown
        // table put them, some by the lexer's probe past their pair of slots.
        .name = "a table of names that share their first 16 bytes, grown while they are made",
        .argument = 4,
        .expected = INT64_C(7006060),
        .source =
          "#define E(n) SHARED_FIRST_16_BYTES_##n,\n"
          "#define E10(n) E(n##0) E(n##1) E(n##2) E(n##3) E(n##4) E(n##5) E(n##6) E(n##7) E(n##8) E(n##9)\n"
          "#define E100(n) E10(n##0) E10(n##1) E10(n##2) E10(n##3) E10(n##4) E10(n##5) E10(n##6) E10(n##7) E10(n##8) E10(n##9)\n"
          "#define E1000(n) E100(n##0) E100(n##1) E100(n##2) E100(n##3) E100(n##4) E100(n##5) E100(n##6) E100(n##7) E100(n##8) E100(n##9)\n"
          "enum Many\n"
          "{\n"
          "    E1000(1) E1000(2) E1000(3) E1000(4) E1000(5) E1000(6)\n"
          "    MANY_END\n"
          "};\n"
          "long run(long x)\n"
          "{\n"
          "    return x * MANY_END +\n"
          "        SHARED_FIRST_16_BYTES_1000 * 1 +\n"
          "        SHARED_FIRST_16_BYTES_1097 * 2 +\n"
          "        SHARED_FIRST_16_BYTES_1194 * 3 +\n"
          "        SHARED_FIRST_16_BYTES_1291 * 4 +\n"
          "        SHARED_FIRST_16_BYTES_1388 * 5 +\n"
          "        SHARED_FIRST_16_BYTES_1485 * 6 +\n"
          "        SHARED_FIRST_16_BYTES_1582 * 7 +\n"
          "        SHARED_FIRST_16_BYTES_1679 * 8 +\n"
          "        SHARED_FIRST_16_BYTES_1776 * 9 +\n"
          "        SHARED_FIRST_16_BYTES_1873 * 10 +\n"
          "        SHARED_FIRST_16_BYTES_1970 * 11 +\n"
          "        SHARED_FIRST_16_BYTES_2067 * 12 +\n"
          "        SHARED_FIRST_16_BYTES_2164 * 13 +\n"
          "        SHARED_FIRST_16_BYTES_2261 * 14 +\n"
          "        SHARED_FIRST_16_BYTES_2358 * 15 +\n"
          "        SHARED_FIRST_16_BYTES_2455 * 16 +\n"
          "        SHARED_FIRST_16_BYTES_2552 * 17 +\n"
          "        SHARED_FIRST_16_BYTES_2649 * 18 +\n"
          "        SHARED_FIRST_16_BYTES_2746 * 19 +\n"
          "        SHARED_FIRST_16_BYTES_2843 * 20 +\n"
          "        SHARED_FIRST_16_BYTES_2940 * 21 +\n"
          "        SHARED_FIRST_16_BYTES_3037 * 22 +\n"
          "        SHARED_FIRST_16_BYTES_3134 * 23 +\n"
          "        SHARED_FIRST_16_BYTES_3231 * 24 +\n"
          "        SHARED_FIRST_16_BYTES_3328 * 25 +\n"
          "        SHARED_FIRST_16_BYTES_3425 * 26 +\n"
          "        SHARED_FIRST_16_BYTES_3522 * 27 +\n"
          "        SHARED_FIRST_16_BYTES_3619 * 28 +\n"
          "        SHARED_FIRST_16_BYTES_3716 * 29 +\n"
          "        SHARED_FIRST_16_BYTES_3813 * 30 +\n"
          "        SHARED_FIRST_16_BYTES_3910 * 31 +\n"
          "        SHARED_FIRST_16_BYTES_4007 * 32 +\n"
          "        SHARED_FIRST_16_BYTES_4104 * 33 +\n"
          "        SHARED_FIRST_16_BYTES_4201 * 34 +\n"
          "        SHARED_FIRST_16_BYTES_4298 * 35 +\n"
          "        SHARED_FIRST_16_BYTES_4395 * 36 +\n"
          "        SHARED_FIRST_16_BYTES_4492 * 37 +\n"
          "        SHARED_FIRST_16_BYTES_4589 * 38 +\n"
          "        SHARED_FIRST_16_BYTES_4686 * 39 +\n"
          "        SHARED_FIRST_16_BYTES_4783 * 40 +\n"
          "        SHARED_FIRST_16_BYTES_4880 * 41 +\n"
          "        SHARED_FIRST_16_BYTES_4977 * 42 +\n"
          "        SHARED_FIRST_16_BYTES_5074 * 43 +\n"
          "        SHARED_FIRST_16_BYTES_5171 * 44 +\n"
          "        SHARED_FIRST_16_BYTES_5268 * 45 +\n"
          "        SHARED_FIRST_16_BYTES_5365 * 46 +\n"
          "        SHARED_FIRST_16_BYTES_5462 * 47 +\n"
          "        SHARED_FIRST_16_BYTES_5559 * 48 +\n"
          "        SHARED_FIRST_16_BYTES_5656 * 49 +\n"
          "        SHARED_FIRST_16_BYTES_5753 * 50 +\n"
          "        SHARED_FIRST_16_BYTES_5850 * 51 +\n"
          "        SHARED_FIRST_16_BYTES_5947 * 52 +\n"
          "        SHARED_FIRST_16_BYTES_6044 * 53 +\n"
          "        SHARED_FIRST_16_BYTES_6141 * 54 +\n"
          "        SHARED_FIRST_16_BYTES_6238 * 55 +\n"
          "        SHARED_FIRST_16_BYTES_6335 * 56 +\n"
          "        SHARED_FIRST_16_BYTES_6432 * 57 +\n"
          "        SHARED_FIRST_16_BYTES_6529 * 58 +\n"
          "        SHARED_FIRST_16_BYTES_6626 * 59 +\n"
          "        SHARED_FIRST_16_BYTES_6723 * 60;\n"
          "}\n",
    },
    {
        .name = "record alignment before the tag and on both sides of the body",
        .argument = 3,
        .expected = 13,
        .source =
          "#define LAYOUT(T, s, a) (sizeof(T) == s && _Alignof(T) == a)\n"
          "struct __attribute__((aligned(64))) Lead { char c; };\n"
          "struct __attribute__((aligned(16))) Both { char c; int x; } __attribute__((packed, aligned(8)));\n"
          "struct __attribute__((aligned(8))) TailWins { char c; int x; } __attribute__((aligned(32)));\n"
          "union __attribute__((aligned)) U { char c; int x; };\n"
          "struct Holder { char c; struct Lead inner; };\n"
          "static struct Lead global[2] = { { 1 }, { 2 } };\n"
          "long run(long x)\n"
          "{\n"
          "    struct Lead local[2]; local[0].c = 3; local[1].c = 4;\n"
          "    return x + (LAYOUT(struct Lead, 64, 64) && LAYOUT(struct Both, 16, 16)\n"
          "        && __builtin_offsetof(struct Both, x) == 1 && LAYOUT(struct TailWins, 32, 32)\n"
          "        && LAYOUT(union U, 16, 16) && LAYOUT(struct Holder, 128, 64)\n"
          "        && __builtin_offsetof(struct Holder, inner) == 64\n"
          "        && ((unsigned long)&global[1] & 63) == 0 && ((unsigned long)&local[1] & 63) == 0\n"
          "        && global[0].c + global[1].c + local[0].c + local[1].c == 10) * 10;\n"
          "}\n",
    },
    {
        .name = "member alignment survives a trailing packed attribute",
        .argument = 5,
        .expected = 15,
        .source =
          "#define LAYOUT(T, s, a) (sizeof(T) == s && _Alignof(T) == a)\n"
          "struct LateMove { char c; long long x __attribute__((aligned(4))); char tail; } __attribute__((packed));\n"
          "struct LateSame { char c[4]; int x __attribute__((aligned(4))); } __attribute__((packed));\n"
          "struct LateHigh { char c; _Alignas(16) int x; } __attribute__((packed));\n"
          "union LateUnion { char c[5]; __attribute__((aligned(8))) int x; } __attribute__((packed));\n"
          "struct __attribute__((packed)) Early { char c; long long x __attribute__((aligned(4))); char tail; };\n"
          "static const struct LateMove table[2] = { { 1, 21, 2 }, { 3, 37, 4 } };\n"
          "long run(long x)\n"
          "{\n"
          "    struct LateMove local = table[x & 1];\n"
          "    return x + (LAYOUT(struct LateMove, 16, 4) && __builtin_offsetof(struct LateMove, x) == 4\n"
          "        && __builtin_offsetof(struct LateMove, tail) == 12 && LAYOUT(struct LateSame, 8, 4)\n"
          "        && LAYOUT(struct LateHigh, 32, 16) && __builtin_offsetof(struct LateHigh, x) == 16\n"
          "        && LAYOUT(union LateUnion, 8, 8) && LAYOUT(struct Early, 16, 4)\n"
          "        && __builtin_offsetof(struct Early, x) == 4 && local.c == 3 && local.x == 37 && local.tail == 4) * 10;\n"
          "}\n",
    },
    {
        // #4248: #pragma clang fp eval_method's double and extended, at file scope and a block's start: promoted
        // operands, unary operators, conditional arms and constants; a compound assignment's and ++'s own type beside its
        // promoted floating right operand; a double passed to a variadic function as a long double (a float still as a
        // double). The value is clang's at -O0, at -O2 -fwrapv and under UBSan.
        .name = "clang fp eval_method's double and extended evaluation",
        .argument = 7,
        .expected = 101827537,
        .source =
          "#define TYPE(e, t) _Generic((e), t: 1, default: 0)\n"
          "static long inspect(int n, ...)\n"
          "{\n"
          "    __builtin_va_list ap;\n"
          "    __builtin_va_start(ap, n);\n"
          "    double f = __builtin_va_arg(ap, double);\n"
          "    long double d = __builtin_va_arg(ap, long double);\n"
          "    __builtin_va_end(ap);\n"
          "    return (long)(f * 8) + (long)(d - 9007199254740992.0L);\n"
          "}\n"
          "#pragma clang fp eval_method(double)\n"
          "static const double folded = 16777216.0f + 1.0f;\n"
          "static long by_double(long x)\n"
          "{\n"
          "    volatile float a = 16777216.0f, b = 1.0f;\n"
          "    float c = a, e = a, p = a;\n"
          "    c += 1;\n"
          "    e += b;\n"
          "    float q = p++;\n"
          "    double s = a + b;\n"
          "    double neg = -(a + b);\n"
          "    double arm = x ? a + b : b;\n"
          "    volatile long big = 16777217;\n"
          "    volatile float zero = 0.0f;\n"
          "    float m = 3.0f;\n"
          "    m *= big;\n"
          "    int k = 16777217;\n"
          "    k += zero;\n"
          "    return (long)(s - 16777216.0) + (long)(c - 16777216.0f) * 2 + (long)(e - 16777216.0f) * 4 + (long)(q - p + 1.0f) * 8 +\n"
          "           (long)(folded - 16777216.0) * 16 + (neg < -16777216.5) * 32 + (long)(arm - (x ? 16777216.0 : 0.0)) * 64 +\n"
          "           (TYPE(a + b, double) & TYPE(-a, double) & TYPE(x ? a : b, double) & TYPE(x ? 1 : b, double) & TYPE(1 ? a : 2, double) &\n"
          "            TYPE((a, b), float) & (sizeof(a * b) == 8)) * 128 + (m == 50331648.0f) * 256 + (k == 16777217) * 512;\n"
          "}\n"
          "#pragma clang fp eval_method(extended)\n"
          "static double fixed(double v)\n"
          "{\n"
          "    return v;\n"
          "}\n"
          "static long by_extended(long x)\n"
          "{\n"
          "    volatile double a = 9007199254740992.0, b = 1.0;\n"
          "    volatile float f = (float)x / 4.0f;\n"
          "    double c = a, e = a;\n"
          "    c += 1;\n"
          "    e += b;\n"
          "    long double s = a + b;\n"
          "    long double t = fixed(a + 1.0) - a;\n"
          "    long double arm = x ? a + b : a;\n"
          "    volatile long wide = 9007199254740993;\n"
          "    double w = 3.0;\n"
          "    w *= wide;\n"
          "    return (long)(s - a) + (long)(c - a) * 2 + (long)(e - a) * 4 + (long)t * 8 + (long)(arm - a) * 16 + inspect(2, f, a) * 32 +\n"
          "           (TYPE(+f, long double) & TYPE(a * b, long double) & TYPE(x ? f : a, long double) & (sizeof(f + f) == 16)) * 4096 +\n"
          "           (w == 27021597764222976.0) * 8192;\n"
          "}\n"
          "#pragma clang fp eval_method(source)\n"
          "long run(long x)\n"
          "{\n"
          "    float g = (float)x;\n"
          "    long r = TYPE(g + g, float);\n"
          "    {\n"
          "#pragma clang fp eval_method(double)\n"
          "        r += TYPE(g + g, double) * 2;\n"
          "    }\n"
          "    r += TYPE(g + g, float) * 4;\n"
          "    return by_double(x) * 100000 + by_extended(x) * 10 + r;\n"
          "}\n",
    },
    {
        .name = "pragma pack caps explicit member alignment and keeps record alignment",
        .argument = 7,
        .expected = 17,
        .source =
          "#define LAYOUT(T, s, a) (sizeof(T) == s && _Alignof(T) == a)\n"
          "#pragma pack(push, 1)\n"
          "struct A { char c; int x __attribute__((aligned(8))); short y; };\n"
          "struct B { char c; _Alignas(16) long x; char y; } __attribute__((aligned(4)));\n"
          "union U { char c[5]; __attribute__((aligned(8))) int x; };\n"
          "struct __attribute__((aligned(8))) C { char c; int x __attribute__((packed, aligned(8))); };\n"
          "#pragma pack(pop)\n"
          "struct Outside { char c; _Alignas(8) int x; };\n"
          "long run(long x)\n"
          "{\n"
          "    return x + (LAYOUT(struct A, 7, 1) && __builtin_offsetof(struct A, x) == 1\n"
          "        && __builtin_offsetof(struct A, y) == 5 && LAYOUT(struct B, 12, 4)\n"
          "        && __builtin_offsetof(struct B, x) == 1 && __builtin_offsetof(struct B, y) == 9\n"
          "        && LAYOUT(union U, 5, 1) && LAYOUT(struct C, 8, 8) && __builtin_offsetof(struct C, x) == 1\n"
          "        && LAYOUT(struct Outside, 16, 8) && __builtin_offsetof(struct Outside, x) == 8) * 10;\n"
          "}\n",
    },
    {
        // Static rows whose entries a member takes as they are, written in runs past the walk (#3743): bit-fields of
        // every unit size, signed, unsigned, a _Bool's and an enum's, with numbers and enumerators at their ranges'
        // ends; integer members; and in the rows what stops a run and lets it go on: an operation, a designator, a
        // negative number, an array and a record member in braces and without, a row cut short, a trailing comma, and
        // rows without braces; a _Bool member given 2 and an enumerator of 2, which it holds as 1.
        .name = "static rows whose entries are written in runs",
        .argument = 3,
        .expected = INT64_C(-3758284331580458538),
        .source =
          "enum Kind { KIND_NONE, KIND_ONE, KIND_TWO, KIND_SEVEN = 7, KIND_BIG = 200 };\n"
          "enum Mode { MODE_A = 1, MODE_B = 2, MODE_C = 3 };\n"
          "struct Inner { unsigned char lo : 4; unsigned char hi : 4; short tail; };\n"
          "struct Row\n"
          "{\n"
          "    unsigned short op : 10;\n"
          "    unsigned char size : 3;\n"
          "    signed char delta : 5;\n"
          "    _Bool flag : 1;\n"
          "    enum Mode mode : 2;\n"
          "    unsigned int wide : 20;\n"
          "    unsigned long long big : 40;\n"
          "    long long small : 7;\n"
          "    unsigned char plain;\n"
          "    short half;\n"
          "    enum Kind kind;\n"
          "    _Bool truth;\n"
          "    unsigned char bytes[2];\n"
          "    struct Inner inner;\n"
          "    int last;\n"
          "};\n"
          "static const struct Row rows[] = {\n"
          "    { 1023, 7, 15, 1, MODE_C, 1048575, 1099511627775ull, 63, KIND_BIG, KIND_TWO, KIND_SEVEN, 1, { 1, 2 }, { 15, 1, 300 }, KIND_ONE },\n"
          "    { KIND_SEVEN, KIND_TWO, KIND_ONE, KIND_NONE, MODE_A, KIND_BIG, 12345, -64, 255, -32768, KIND_NONE, 0, { 3, 4 }, { 1, 2, 3 }, -1 },\n"
          "    { 5, 6, MODE_A | MODE_B, 1, MODE_B, 7, 8, 9, 10, 11, KIND_ONE, KIND_TWO, 5, 6, 7, 8, 9, 10 },\n"
          "    { .size = 2, 3, 1, MODE_C, 4, 5, 6, 7, 8, KIND_TWO, },\n"
          "    { 100, 1, -16, 0 },\n"
          "    { 2 + 3, 4, 5, 1, MODE_A, 6, 7, 8, 9, 10, KIND_BIG, 2, { 11 }, { .hi = 12 }, 13 },\n"
          "};\n"
          "struct Flat { unsigned a : 3; unsigned b : 5; enum Kind c; };\n"
          "static struct Flat flats[3] = { 1, 2, KIND_ONE, 3, 4, KIND_TWO, 5, 6, KIND_SEVEN };\n"
          "long run(long x)\n"
          "{\n"
          "    static const struct Row local = { 9, 1, 2, 1, MODE_B, 3, 4, 5, 6, 7, KIND_TWO, 1, { 8, 9 }, { 10, 11, 12 }, 13 };\n"
          "    unsigned long sum = (unsigned long)x;\n"
          "    for (unsigned i = 0; i < sizeof(rows) / sizeof(rows[0]); i += 1)\n"
          "    {\n"
          "        const struct Row* r = &rows[i];\n"
          "        sum = sum * 31 + r->op + r->size + (unsigned long)(long)r->delta + r->flag + r->mode + r->wide + r->big + (unsigned long)r->small;\n"
          "        sum = sum * 31 + r->plain + (unsigned long)(long)r->half + r->kind + r->truth + r->bytes[0] + r->bytes[1] + r->inner.lo + r->inner.hi + (unsigned long)(long)r->inner.tail + (unsigned long)(long)r->last;\n"
          "    }\n"
          "    for (unsigned i = 0; i < 3; i += 1)\n"
          "    {\n"
          "        sum = sum * 31 + flats[i].a + flats[i].b + flats[i].c;\n"
          "    }\n"
          "    sum = sum * 31 + local.op + local.wide + local.big + local.kind + local.inner.tail + (unsigned long)(long)local.last;\n"
          "    return (long)sum;\n"
          "}\n",
    },
    {
        .name = "modifications clang sequences: increments through pointers, assignments in conditions, commas, logical operators, conditionals' arms, statement expressions, calls' arguments and designated elements",
        .argument = 5,
        .expected = INT64_C(436),
        .source =
          "struct N\n"
          "{\n"
          "    struct N* next;\n"
          "    int v;\n"
          "};\n"
          "static int twice(int a)\n"
          "{\n"
          "    return a * 2;\n"
          "}\n"
          "static int pair(int a, int b)\n"
          "{\n"
          "    return a * 10 + b;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    struct N nodes[3] = { { &nodes[1], 1 }, { &nodes[2], 2 }, { 0, 3 } };\n"
          "    struct N* n = &nodes[0];\n"
          "    int a[16] = { 0 };\n"
          "    int s[4] = { 5, 6, 7, 8 };\n"
          "    int* p = a;\n"
          "    int* q = s;\n"
          "    int i = 0;\n"
          "    int j = 0;\n"
          "    int rc = 0;\n"
          "    *p++ = 1;\n"
          "    int c = *q++;\n"
          "    if ((rc = twice(rc + 1)) != 0)\n"
          "    {\n"
          "        x += rc;\n"
          "    }\n"
          "    while ((n = n->next) != 0)\n"
          "    {\n"
          "        x += n->v;\n"
          "    }\n"
          "    for (i = 0, j = 0; i < 3; i++, j++)\n"
          "    {\n"
          "        a[i + 1] = j;\n"
          "    }\n"
          "    x = x + 1;\n"
          "    i = j = 0;\n"
          "    x += (i++, i++, i);\n"
          "    x += i++ && i++;\n"
          "    x += c ? i++ : i++;\n"
          "    x += ({ int t = i; i = t + 1; t; });\n"
          "    x += ({ i++; }) + j;\n"
          "    a[i] = j++;\n"
          "    x += pair(i++, 3) + pair(twice(j++), 4);\n"
          "    x += ({ int u = j++; u + j; });\n"
          "    int b[3] = { [0] = i++, [2] = j };\n"
          "    x = x * 3 + b[0] + b[2] + i + j + a[1] + a[2] + a[3] + a[i] + c + *p + *q;\n"
          "    return x;\n"
          "}\n",
        .loud = true,
    },
    {
        .name = "accesses C orders in expressions of more than 64 tokens and 16 names, a cast's comma, a conditional's arms, a parenthesized name modified",
        .argument = 5,
        .expected = INT64_C(8493),
        .source =
          "long run(long x)\n"
          "{\n"
          "    long a = x;\n"
          "    long b = 2;\n"
          "    long c = 3;\n"
          "    long d = 4;\n"
          "    long e = 5;\n"
          "    long f = 6;\n"
          "    long g = 7;\n"
          "    long h = 8;\n"
          "    long y = 0;\n"
          "    long z = 0;\n"
          "    z = (a + b + c + d + e + f + g + h + a + b + c + d + e + f + g + h + a) > 0 && (y = a + b + c + d + e + f + g + h + a + b + c + d + e + f + g + h + y) > 0, z += y;\n"
          "    y = (long)((z = a + 1), z + 1);\n"
          "    y += x > 3 ? (z = 1) : z + 2;\n"
          "    (z) = z + 1, a++;\n"
          "    a = (c + d + e + f + g + c + d + e + f + g + c + d + e + f + g + c + d + e + f + g + c + d + e + f + g + c + d + e) * 2 + (h = a, h + 1) + (b++, b);\n"
          "    return y * 1000 + z * 100 + a + h + b;\n"
          "}\n",
        .loud = true,
    },
    {
        .name = "a const record qualifies its members, a nested array's too, but a pointer member's pointee stays writable (test-direct's runtime fixture until #3820)",
        .argument = 0,
        .expected = INT64_C(63),
        .source =
          "struct Inner\n"
          "{\n"
          "    int value;\n"
          "    int values[2];\n"
          "};\n"
          "\n"
          "struct Outer\n"
          "{\n"
          "    struct Inner nested;\n"
          "    int *pointer;\n"
          "    unsigned bits : 4;\n"
          "};\n"
          "\n"
          "// An outer const record qualifies its members, including a nested array, but a pointer member's\n"
          "// pointee stays writable. These reads, a write through that pointer and ordinary mutable member stores sum to 63.\n"
          "int strictness_run(void)\n"
          "{\n"
          "    int pointed = 5;\n"
          "    struct Outer object;\n"
          "    object.nested.value = 11;\n"
          "    object.nested.values[0] = 13;\n"
          "    object.nested.values[1] = 17;\n"
          "    object.pointer = &pointed;\n"
          "    object.bits = 3;\n"
          "    const struct Outer *const p = &object;\n"
          "    const int *values = ((void)0, p->nested.values);\n"
          "    *p->pointer = 19;\n"
          "    return p->nested.value + values[0] + values[1] + *p->pointer + (int)p->bits;\n"
          "}\n"
          "\n"
          "long run(long x)\n"
          "{\n"
          "    return strictness_run() + x;\n"
          "}\n",
    },
    {
        .name = "unsigned and signed __int128 compared with unequal high or low halves, as truth values and with zero (test-direct's runtime fixture until #3820)",
        .argument = 0,
        .expected = INT64_C(63),
        .source =
          "typedef unsigned __int128 U;\n"
          "typedef __int128 S;\n"
          "\n"
          "// A bit for each group of comparisons. The volatile objects supply runtime values with unequal high or low halves.\n"
          "int strictness_run(void)\n"
          "{\n"
          "    volatile U a = (U)1 << 64;\n"
          "    volatile U b = (U)1 << 32;\n"
          "    volatile U c = ((U)1 << 64) + 1;\n"
          "    volatile S min = (S)((U)1 << 127);\n"
          "    volatile U zero = (U)0;\n"
          "    int bits = 0;\n"
          "    if (a != b && a == ((U)1 << 64) && zero != a)\n"
          "    {\n"
          "        bits |= 1;\n"
          "    }\n"
          "    if (a > b && b < a && a >= b && b <= a)\n"
          "    {\n"
          "        bits |= 2;\n"
          "    }\n"
          "    if (a < c && !(a >= c) && c > a && !(c <= a))\n"
          "    {\n"
          "        bits |= 4;\n"
          "    }\n"
          "    if (min < -1 && min < (S)a && (U)min > a)\n"
          "    {\n"
          "        bits |= 8;\n"
          "    }\n"
          "    if (a && !zero && (_Bool)b && !(zero || !a))\n"
          "    {\n"
          "        bits |= 16;\n"
          "    }\n"
          "    if (a > 0 && 0 < b && zero <= 0 && 0 >= zero)\n"
          "    {\n"
          "        bits |= 32;\n"
          "    }\n"
          "    return bits;\n"
          "}\n"
          "\n"
          "long run(long x)\n"
          "{\n"
          "    return strictness_run() + x;\n"
          "}\n",
    },
    {
        .name = "overrides under -w the path writes as clang does (#4203): static tables' braced lists that replace a sub-object (its rest zero, nested and partial ones, an empty one, a bit-field's), strings over longer ones and a list, an element over a list's zero, constants over constants in any order",
        .argument = 5,
        .expected = INT64_C(649532505),
        .source =
          "struct S { int a, b, c; };\n"
          "struct T { struct S s; int z; };\n"
          "struct B { unsigned a : 4, b : 4, c : 4; };\n"
          "struct C { char c[4]; int x; };\n"
          "static int a1[1][2] = { [0] = { 1, 2 }, [0] = { 3 } };\n"
          "static struct S s1[2] = { [1] = { 1, 2, 3 }, [0] = { 4, 5, 6 }, [1] = { .b = 9 } };\n"
          "static struct T t1[2] = { [0].s = { 1, 2, 3 }, [0].z = 4, [0].s.b = 7, [1] = { { 5, 6, 7 }, 8 }, [1].s = { .c = 1 } };\n"
          "static char c1[3][4] = { [2] = \"abc\", [0] = { 'x', 'y', 'z' }, [0] = \"q\", [1] = \"rs\", [1][3] = 'w' };\n"
          "static struct B b1[2] = { [0] = { .a = 1, .b = 2, .c = 3 }, [0] = { .b = 5 }, [1] = { 7, 7, 7 }, [1].a = 2 };\n"
          "static int d1[3][2] = { [2] = { 5, 6 }, [1] = { 3, 4 }, [0] = { 1, 2 }, [2][0] = 9 };\n"
          "static int e1[2][3] = { [1] = { 1, 2, 3 }, [0] = { 4 }, [1] = {}, [0][2] = 5 };\n"
          "static struct C f1 = { .x = 1, .c = \"abc\", .c = { [1] = 'q' } };\n"
          "static const int g1[8] = { [6] = 1, [4] = 2, [2] = 3, [0] = 4, 5, 6, 7 };\n"
          "static const char h1[2][6] = { [0] = \"hello\", [1] = \"world\", [0] = \"hi\" };\n"
          "static unsigned long hash(unsigned long h, const void *p, unsigned long n)\n"
          "{\n"
          "    const unsigned char *b = (const unsigned char *)p;\n"
          "    for (unsigned long i = 0; i < n; i += 1)\n"
          "    {\n"
          "        h = h * 131u + b[i];\n"
          "    }\n"
          "    return h;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    unsigned long h = (unsigned long)x;\n"
          "    h = hash(h, a1, sizeof(a1));\n"
          "    h = hash(h, s1, sizeof(s1));\n"
          "    h = hash(h, t1, sizeof(t1));\n"
          "    h = hash(h, c1, sizeof(c1));\n"
          "    h = hash(h, b1, sizeof(b1));\n"
          "    h = hash(h, d1, sizeof(d1));\n"
          "    h = hash(h, e1, sizeof(e1));\n"
          "    h = hash(h, &f1, sizeof(f1));\n"
          "    h = hash(h, g1, sizeof(g1));\n"
          "    h = hash(h, h1, sizeof(h1));\n"
          "    return (long)(h % 1000000007u) + a1[0][1] * 1000000000L + s1[1].c;\n"
          "}\n",
    },
    {
        .name = "overrides under -w the path writes as clang does (#4203): locals' and a compound literal's braced lists that replace a sub-object (the rest zeroed after the entries), a string over a longer one, computed values over constants, bit-fields",
        .argument = 5,
        .expected = INT64_C(32363050),
        .source =
          "struct S { int a, b, c; };\n"
          "struct B { unsigned a : 4, b : 4, c : 4; };\n"
          "static unsigned long hash(unsigned long h, const void *p, unsigned long n)\n"
          "{\n"
          "    const unsigned char *b = (const unsigned char *)p;\n"
          "    for (unsigned long i = 0; i < n; i += 1)\n"
          "    {\n"
          "        h = h * 131u + b[i];\n"
          "    }\n"
          "    return h;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    int k = (int)x;\n"
          "    int a2[1][2] = { [0] = { 1, 2 }, [0] = { k } };\n"
          "    struct S s2[3] = { [2] = { 1, 2, 3 }, [1] = { 4, 5, 6 }, [0] = { 7, 8, k }, [2] = { .b = k } };\n"
          "    char c2[2][4] = { [0] = \"abc\", [0] = \"d\", [1] = \"xy\" };\n"
          "    int d2[2][3] = { [1] = { 1, 2, 3 }, [0] = { 4 }, [1] = {}, [0][2] = k };\n"
          "    struct S *p2 = (struct S[2]){ [1] = { 1, 2, 3 }, [0] = { 4, 5, 6 }, [1] = { .c = k } };\n"
          "    struct B b2 = { .b = 1, .a = 2, .b = (unsigned)k };\n"
          "    int e2[4] = { [3] = 1, [1] = 2, [2] = 3, [0] = 4, [3] = k };\n"
          "    struct S f2[2] = { [1] = { 1, 2, 3 }, [0] = { 4, 5, 6 }, [1].c = 7, [1] = { k } };\n"
          "    unsigned long h = (unsigned long)x;\n"
          "    h = hash(h, a2, sizeof(a2));\n"
          "    h = hash(h, s2, sizeof(s2));\n"
          "    h = hash(h, c2, sizeof(c2));\n"
          "    h = hash(h, d2, sizeof(d2));\n"
          "    h = hash(h, p2, 2 * sizeof(struct S));\n"
          "    h = hash(h, &b2, sizeof(b2));\n"
          "    h = hash(h, e2, sizeof(e2));\n"
          "    h = hash(h, f2, sizeof(f2));\n"
          "    return (long)(h % 1000000007u) + a2[0][1] * 1000000000L + s2[2].c + p2[1].a;\n"
          "}\n",
    },
    {
        .name = "designators in any order (#4218): a table's going down, another's in no order, records' braced lists in no order, and constants written again over some, each checked once at the walk's end",
        .argument = 5,
        .expected = INT64_C(972650715),
        .source =
          "struct R { short a; char b; int c[2]; };\n"
          "static const int down[300] = {\n"
          "    [299] = 2094, [297] = 2080, [295] = 2066, [293] = 2052, [291] = 2038, [289] = 2024,\n"
          "    [287] = 2010, [285] = 1996, [283] = 1982, [281] = 1968, [279] = 1954, [277] = 1940,\n"
          "    [275] = 1926, [273] = 1912, [271] = 1898, [269] = 1884, [267] = 1870, [265] = 1856,\n"
          "    [263] = 1842, [261] = 1828, [259] = 1814, [257] = 1800, [255] = 1786, [253] = 1772,\n"
          "    [251] = 1758, [249] = 1744, [247] = 1730, [245] = 1716, [243] = 1702, [241] = 1688,\n"
          "    [239] = 1674, [237] = 1660, [235] = 1646, [233] = 1632, [231] = 1618, [229] = 1604,\n"
          "    [227] = 1590, [225] = 1576, [223] = 1562, [221] = 1548, [219] = 1534, [217] = 1520,\n"
          "    [215] = 1506, [213] = 1492, [211] = 1478, [209] = 1464, [207] = 1450, [205] = 1436,\n"
          "    [203] = 1422, [201] = 1408, [199] = 1394, [197] = 1380, [195] = 1366, [193] = 1352,\n"
          "    [191] = 1338, [189] = 1324, [187] = 1310, [185] = 1296, [183] = 1282, [181] = 1268,\n"
          "    [179] = 1254, [177] = 1240, [175] = 1226, [173] = 1212, [171] = 1198, [169] = 1184,\n"
          "    [167] = 1170, [165] = 1156, [163] = 1142, [161] = 1128, [159] = 1114, [157] = 1100,\n"
          "    [155] = 1086, [153] = 1072, [151] = 1058, [149] = 1044, [147] = 1030, [145] = 1016,\n"
          "    [143] = 1002, [141] = 988, [139] = 974, [137] = 960, [135] = 946, [133] = 932,\n"
          "    [131] = 918, [129] = 904, [127] = 890, [125] = 876, [123] = 862, [121] = 848,\n"
          "    [119] = 834, [117] = 820, [115] = 806, [113] = 792, [111] = 778, [109] = 764,\n"
          "    [107] = 750, [105] = 736, [103] = 722, [101] = 708, [99] = 694, [97] = 680,\n"
          "    [95] = 666, [93] = 652, [91] = 638, [89] = 624, [87] = 610, [85] = 596, [83] = 582,\n"
          "    [81] = 568, [79] = 554, [77] = 540, [75] = 526, [73] = 512, [71] = 498, [69] = 484,\n"
          "    [67] = 470, [65] = 456, [63] = 442, [61] = 428, [59] = 414, [57] = 400, [55] = 386,\n"
          "    [53] = 372, [51] = 358, [49] = 344, [47] = 330, [45] = 316, [43] = 302, [41] = 288,\n"
          "    [39] = 274, [37] = 260, [35] = 246, [33] = 232, [31] = 218, [29] = 204, [27] = 190,\n"
          "    [25] = 176, [23] = 162, [21] = 148, [19] = 134, [17] = 120, [15] = 106, [13] = 92,\n"
          "    [11] = 78, [9] = 64, [7] = 50, [5] = 36, [3] = 22, [1] = 8,\n"
          "};\n"
          "static int mixed[300] = {\n"
          "    [261] = 1307, [186] = 932, [90] = 452, [96] = 482, [267] = 1337, [84] = 422,\n"
          "    [231] = 1157, [252] = 1262, [243] = 1217, [48] = 242, [15] = 77, [291] = 1457,\n"
          "    [0] = 2, [237] = 1187, [120] = 602, [132] = 662, [24] = 122, [141] = 707, [27] = 137,\n"
          "    [285] = 1427, [3] = 17, [264] = 1322, [18] = 92, [240] = 1202, [54] = 272,\n"
          "    [114] = 572, [9] = 47, [108] = 542, [288] = 1442, [162] = 812, [198] = 992,\n"
          "    [129] = 647, [63] = 317, [87] = 437, [297] = 1487, [21] = 107, [165] = 827,\n"
          "    [81] = 407, [126] = 632, [66] = 332, [201] = 1007, [102] = 512, [144] = 722,\n"
          "    [294] = 1472, [159] = 797, [279] = 1397, [138] = 692, [195] = 977, [216] = 1082,\n"
          "    [189] = 947, [72] = 362, [228] = 1142, [12] = 62, [156] = 782, [93] = 467,\n"
          "    [225] = 1127, [6] = 32, [273] = 1367, [75] = 377, [174] = 872, [183] = 917,\n"
          "    [168] = 842, [180] = 902, [210] = 1052, [33] = 167, [111] = 557, [282] = 1412,\n"
          "    [78] = 392, [204] = 1022, [39] = 197, [117] = 587, [213] = 1067, [246] = 1232,\n"
          "    [255] = 1277, [123] = 617, [105] = 527, [99] = 497, [207] = 1037, [153] = 767,\n"
          "    [51] = 257, [45] = 227, [258] = 1292, [270] = 1352, [147] = 737, [222] = 1112,\n"
          "    [219] = 1097, [150] = 752, [69] = 347, [177] = 887, [171] = 857, [30] = 152,\n"
          "    [42] = 212, [276] = 1382, [36] = 182, [192] = 962, [57] = 287, [135] = 677,\n"
          "    [60] = 302, [249] = 1247, [234] = 1172, [24] = -24, [69] = -69, [141] = -141,\n"
          "    [123] = -123, [33] = -33, [186] = -186, [30] = -30, [99] = -99, [81] = -81,\n"
          "    [285] = -285, [111] = -111, [129] = -129,\n"
          "};\n"
          "static struct R recs[40] = {\n"
          "    [9] = { 9, 2, { 27, 99 } }, [16] = { 16, 2, { 48, 176 } },\n"
          "    [39] = { 39, 4, { 117, 429 } }, [34] = { 34, 6, { 102, 374 } },\n"
          "    [28] = { 28, 0, { 84, 308 } }, [36] = { 36, 1, { 108, 396 } },\n"
          "    [19] = { 19, 5, { 57, 209 } }, [8] = { 8, 1, { 24, 88 } },\n"
          "    [31] = { 31, 3, { 93, 341 } }, [12] = { 12, 5, { 36, 132 } },\n"
          "    [29] = { 29, 1, { 87, 319 } }, [21] = { 21, 0, { 63, 231 } },\n"
          "    [20] = { 20, 6, { 60, 220 } }, [24] = { 24, 3, { 72, 264 } },\n"
          "    [23] = { 23, 2, { 69, 253 } }, [6] = { 6, 6, { 18, 66 } },\n"
          "    [7] = { 7, 0, { 21, 77 } }, [11] = { 11, 4, { 33, 121 } },\n"
          "    [14] = { 14, 0, { 42, 154 } }, [13] = { 13, 6, { 39, 143 } },\n"
          "    [32] = { 32, 4, { 96, 352 } }, [18] = { 18, 4, { 54, 198 } },\n"
          "    [33] = { 33, 5, { 99, 363 } }, [3] = { 3, 3, { 9, 33 } },\n"
          "    [30] = { 30, 2, { 90, 330 } }, [25] = { 25, 4, { 75, 275 } },\n"
          "    [5] = { 5, 5, { 15, 55 } }, [17] = { 17, 3, { 51, 187 } },\n"
          "    [22] = { 22, 1, { 66, 242 } }, [4] = { 4, 4, { 12, 44 } },\n"
          "    [37] = { 37, 2, { 111, 407 } }, [15] = { 15, 1, { 45, 165 } },\n"
          "    [27] = { 27, 6, { 81, 297 } }, [38] = { 38, 3, { 114, 418 } },\n"
          "    [26] = { 26, 5, { 78, 286 } }, [2] = { 2, 2, { 6, 22 } },\n"
          "    [35] = { 35, 0, { 105, 385 } }, [0] = { 0, 0, { 0, 0 } }, [1] = { 1, 1, { 3, 11 } },\n"
          "    [10] = { 10, 3, { 30, 110 } },\n"
          "};\n"
          "static struct R again_recs[40] = {\n"
          "    [9] = { 10, 4, { 9 } }, [16] = { 17, 1, { 16 } }, [39] = { 40, 4, { 39 } },\n"
          "    [34] = { 35, 4, { 34 } }, [28] = { 29, 3, { 28 } }, [36] = { 37, 1, { 36 } },\n"
          "    [19] = { 20, 4, { 19 } }, [8] = { 9, 3, { 8 } }, [31] = { 32, 1, { 31 } },\n"
          "    [12] = { 13, 2, { 12 } }, [29] = { 30, 4, { 29 } }, [21] = { 22, 1, { 21 } },\n"
          "    [20] = { 21, 0, { 20 } }, [24] = { 25, 4, { 24 } }, [23] = { 24, 3, { 23 } },\n"
          "    [6] = { 7, 1, { 6 } }, [7] = { 8, 2, { 7 } }, [11] = { 12, 1, { 11 } },\n"
          "    [14] = { 15, 4, { 14 } }, [13] = { 14, 3, { 13 } }, [32] = { 33, 2, { 32 } },\n"
          "    [18] = { 19, 3, { 18 } }, [33] = { 34, 3, { 33 } }, [3] = { 4, 3, { 3 } },\n"
          "    [30] = { 31, 0, { 30 } }, [25] = { 26, 0, { 25 } }, [5] = { 6, 0, { 5 } },\n"
          "    [17] = { 18, 2, { 17 } }, [22] = { 23, 2, { 22 } }, [4] = { 5, 4, { 4 } },\n"
          "    [37] = { 38, 2, { 37 } }, [15] = { 16, 0, { 15 } }, [27] = { 28, 2, { 27 } },\n"
          "    [38] = { 39, 3, { 38 } }, [26] = { 27, 1, { 26 } }, [2] = { 3, 2, { 2 } },\n"
          "    [35] = { 36, 0, { 35 } }, [0] = { 1, 0, { 0 } }, [1] = { 2, 1, { 1 } },\n"
          "    [10] = { 11, 0, { 10 } }, [9] = { .c = { [1] = 109 } },\n"
          "    [16] = { .c = { [1] = 116 } }, [39] = { .c = { [1] = 139 } },\n"
          "    [34] = { .c = { [1] = 134 } }, [28] = { .c = { [1] = 128 } },\n"
          "    [36] = { .c = { [1] = 136 } }, [19] = { .c = { [1] = 119 } },\n"
          "    [8] = { .c = { [1] = 108 } }, [31] = { .c = { [1] = 131 } },\n"
          "    [12] = { .c = { [1] = 112 } },\n"
          "};\n"
          "static unsigned long hash(unsigned long h, const void *p, unsigned long n)\n"
          "{\n"
          "    const unsigned char *b = (const unsigned char *)p;\n"
          "    for (unsigned long i = 0; i < n; i += 1)\n"
          "    {\n"
          "        h = h * 131u + b[i];\n"
          "    }\n"
          "    return h;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    unsigned long h = (unsigned long)x;\n"
          "    h = hash(h, down, sizeof(down));\n"
          "    h = hash(h, mixed, sizeof(mixed));\n"
          "    h = hash(h, recs, sizeof(recs));\n"
          "    h = hash(h, again_recs, sizeof(again_recs));\n"
          "    return (long)(h % 1000000007u);\n"
          "}\n",
    },
    {
        .name = "overrides under -w of values without an effect stay on the path (#4203; the RAD Debugger's arena_alloc(...)): a compound literal's defaults read from globals and then the caller's, loads and constants overridden by later entries and by calls, a record's value partly overridden",
        .argument = 5,
        .expected = INT64_C(2294357),
        .source =
          "struct P { unsigned long flags, reserve, commit; void *backing; const char *file; int line; const char *name; };\n"
          "struct Q { struct P p; long tail; };\n"
          "static unsigned long default_reserve = 64, default_commit = 8, default_flags = 3;\n"
          "static long counter;\n"
          "static unsigned long hash(unsigned long h, const void *p, unsigned long n)\n"
          "{\n"
          "    const unsigned char *b = p;\n"
          "    for (unsigned long i = 0; i < n; i++)\n"
          "        h = (h ^ b[i]) * 1099511628211u;\n"
          "    return h;\n"
          "}\n"
          "static long take(const struct P *p)\n"
          "{\n"
          "    long name = p->name != 0 ? p->name[0] : 0;\n"
          "    return (long)(p->flags * 100000 + p->reserve * 1000 + p->commit * 10) + p->line + p->file[0] + name + (p->backing != 0);\n"
          "}\n"
          "static long bump(long x) { counter += x; return counter; }\n"
          "#define make(...) take(&(struct P){ .reserve = default_reserve, .commit = default_commit, .flags = default_flags, \\\n"
          "                                     .file = \"f\", .line = __LINE__, __VA_ARGS__ })\n"
          "long run(long x)\n"
          "{\n"
          "    long total = make();\n"
          "    total += make(.reserve = (unsigned long)x, .commit = (unsigned long)x + 1, .flags = default_flags + 1,\n"
          "                  .file = \"x\", .line = (int)x, .name = \"n\");\n"
          "    total += make(.reserve = default_commit, .reserve = (unsigned long)bump(x));\n"
          "    struct P local = { .reserve = default_reserve, .line = (int)x, .reserve = default_commit, .line = 2,\n"
          "                       .file = \"y\", .commit = (unsigned long)counter, .commit = 5 };\n"
          "    long arr[4] = { [2] = x, [0] = (long)default_reserve, [2] = x + 1, [0] = 4, [3] = counter, [3] = bump(1) };\n"
          "    struct Q q = { .p.reserve = default_reserve, .p = { .flags = default_flags, .file = \"z\" }, .tail = x };\n"
          "    struct Q r = { .p = local, .p.line = 9, .tail = counter };\n"
          "    unsigned long h = hash(14695981039346656037u, arr, sizeof(arr));\n"
          "    h = hash(h, &q.p.reserve, sizeof(q.p.reserve));\n"
          "    h = hash(h, &q.p.commit, sizeof(q.p.commit));\n"
          "    h = hash(h, &q.tail, sizeof(q.tail));\n"
          "    return total + take(&local) + take(&q.p) + take(&r.p) + r.tail + (long)(h % 1000003u);\n"
          "}\n",
    },
    {
        .name = "cleanup attributes (#3817) on names the homes' census chooses (#3820): each variable stays in the frame, whose address its function takes",
        .argument = 5,
        .expected = INT64_C(113701),
        .loud = true,
        .source =
          "static unsigned long trace;\n"
          "static void note(long* p) { trace = trace * 31u + (unsigned long)*p; *p = -1; }\n"
          "static void seen(int* p) { trace = trace * 37u + (unsigned)*p; }\n"
          "static long homes(long n)\n"
          "{\n"
          "    long a __attribute__((cleanup(note))) = n;\n"
          "    long b = n + 1;\n"
          "    int c __attribute__((cleanup(seen))) = 3;\n"
          "    for (long i = 0; i < n; i += 1)\n"
          "    {\n"
          "        a = a * 3 + i;\n"
          "        b = b + a;\n"
          "        c = c + (int)(a & 7);\n"
          "        a = a ^ b;\n"
          "        c = c ^ (int)b;\n"
          "    }\n"
          "    return a + b + c;\n"
          "}\n"
          "long run(long n)\n"
          "{\n"
          "    long r = homes(n);\n"
          "    return (long)((unsigned long)r * 7u + trace);\n"
          "}\n",
    },
    {
        .name = "cleanup attributes (#3817): a block's end, returns of each class placed across the calls, break and continue out of nested loops and a switch, a specifiers' cleanup, register and const variables, functions with a result, variadic, through void *",
        .argument = 5,
        .expected = INT64_C(3128163569),
        .loud = true,
        .source =
          "struct S { long x, y; };\n"
          "struct Big { long a[6]; };\n"
          "static unsigned long trace;\n"
          "static void note(long* p) { trace = trace * 31u + (unsigned long)*p; }\n"
          "static void bump(long* p) { trace = trace * 31u + (unsigned long)*p; *p += 100; }\n"
          "static void any(void* p) { trace = trace * 37u + *(unsigned char*)p; }\n"
          "static void quiet(const volatile long* p) { trace = trace * 41u + (unsigned long)*p; }\n"
          "static long result(long* p) { trace = trace * 43u + (unsigned long)*p; return 77; }\n"
          "static void more(long* p, ...) { trace = trace * 47u + (unsigned long)*p; }\n"
          "static struct Big big(long* p) { struct Big b = { { *p, 2, 3, 4, 5, 6 } }; trace = trace * 53u + (unsigned long)*p; return b; }\n"
          "static void text(char** p) { trace = trace * 59u + (unsigned long)(*p)[0]; }\n"
          "static void real(double* p) { trace = trace * 61u + (unsigned long)(long)*p; *p = -5.0; }\n"
          "static void pair(struct S* p) { trace = trace * 67u + (unsigned long)(p->x + p->y); }\n"
          "static long nested(long n)\n"
          "{\n"
          "    long a __attribute__((cleanup(bump))) = n;\n"
          "    {\n"
          "        long b __attribute__((cleanup(note))) = 70;\n"
          "        if (n > 2)\n"
          "            return a + b;\n"
          "    }\n"
          "    return a;\n"
          "}\n"
          "static double floating(long n)\n"
          "{\n"
          "    double d __attribute__((cleanup(real))) = (double)n * 1.5;\n"
          "    if (n > 0)\n"
          "        return d + 1.0;\n"
          "    return d;\n"
          "}\n"
          "static char* pointer(long n)\n"
          "{\n"
          "    static char letters[] = \"hello\";\n"
          "    char* p __attribute__((cleanup(text))) = letters + (n & 3);\n"
          "    return p;\n"
          "}\n"
          "static long loops(long n)\n"
          "{\n"
          "    long r = 0;\n"
          "    for (long i = 0; i < 5; i += 1)\n"
          "    {\n"
          "        long a __attribute__((cleanup(note))) = i;\n"
          "        for (long j = 0; j < 4; j += 1)\n"
          "        {\n"
          "            long b __attribute__((cleanup(any))) = j + 10;\n"
          "            if (j == n % 4)\n"
          "                break;\n"
          "            if (j == 1)\n"
          "                continue;\n"
          "            r += j;\n"
          "        }\n"
          "        if (i == n % 5)\n"
          "            continue;\n"
          "        r += i;\n"
          "        if (i == 3)\n"
          "            break;\n"
          "    }\n"
          "    long k = 0;\n"
          "    do\n"
          "    {\n"
          "        long a __attribute__((cleanup(note))) = k * 2;\n"
          "        k += 1;\n"
          "        if (k == n)\n"
          "            continue;\n"
          "        while (k < 3)\n"
          "        {\n"
          "            const long c __attribute__((cleanup(quiet))) = k;\n"
          "            k += 1;\n"
          "            if (n & 1)\n"
          "                break;\n"
          "        }\n"
          "    } while (k < 6);\n"
          "    return r * 10 + k;\n"
          "}\n"
          "static long cases(long n)\n"
          "{\n"
          "    long r = 0;\n"
          "    switch (n % 4)\n"
          "    {\n"
          "        case 0:\n"
          "        {\n"
          "            long a __attribute__((cleanup(note))) = 5;\n"
          "            r = a;\n"
          "            break;\n"
          "        }\n"
          "        case 1:\n"
          "        {\n"
          "            long a __attribute__((cleanup(result))) = 6;\n"
          "            if (n > 4)\n"
          "                break;\n"
          "            r = a * 2;\n"
          "            break;\n"
          "        }\n"
          "        case 2:\n"
          "        {\n"
          "            long a __attribute__((cleanup(more))) = 7;\n"
          "            r = a * 3;\n"
          "        }\n"
          "        default:\n"
          "        {\n"
          "            long a __attribute__((cleanup(big))) = 8;\n"
          "            r += a;\n"
          "            break;\n"
          "        }\n"
          "    }\n"
          "    return r;\n"
          "}\n"
          "static long kinds(long n)\n"
          "{\n"
          "    __attribute__((cleanup(note))) long a = n, b = n + 1;\n"
          "    register long c __attribute__((cleanup(note))) = n + 2;\n"
          "    const long d __attribute__((cleanup(note))) = n + 3;\n"
          "    struct S s __attribute__((cleanup(pair))) = { n, 2 * n };\n"
          "    int i __attribute__((cleanup(any))) = (int)n * 1000;\n"
          "    return a + b + c + d + s.x + i;\n"
          "}\n"
          "static void nothing(long n)\n"
          "{\n"
          "    long a __attribute__((cleanup(note))) = 80 + n;\n"
          "    if (n & 1)\n"
          "        return;\n"
          "    a += 1;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    trace = 0;\n"
          "    long r = nested(x);\n"
          "    r = r * 3 + (long)floating(x);\n"
          "    r = r * 3 + pointer(x)[0];\n"
          "    r = r * 3 + loops(x);\n"
          "    r = r * 3 + cases(x);\n"
          "    r = r * 3 + kinds(x);\n"
          "    nothing(x);\n"
          "    return r ^ (long)(trace & 0xffffffffu);\n"
          "}\n",
    },
    {
        .name = "builtins the path binds late (#3817): float classification on each class of double and float, fabs and fabsf, fences, align_up, align_down and is_aligned on integers, pointers and arrays by constant and variable alignments, the generic and typed overflow builtins over mixed widths and signs and into a pointer's constant, and each one's type",
        .argument = 5,
        .expected = INT64_C(4552948744466989869),
        .loud = true,
        .source =
          "static unsigned long h;\n"
          "static void mix(long v)\n"
          "{\n"
          "    h = (h ^ (unsigned long)v) * 1099511628211UL;\n"
          "}\n"
          "static double doubles(long n, int i)\n"
          "{\n"
          "    static const double d[] = { 0.0, -0.0, 1.5, -2.25, 1e-310, -1e-310, 1e308, -1e308 };\n"
          "    double x = d[(unsigned long)(n + i) % 8u];\n"
          "    if (i == 8)\n"
          "    {\n"
          "        x = __builtin_inf();\n"
          "    }\n"
          "    if (i == 9)\n"
          "    {\n"
          "        x = -__builtin_inf();\n"
          "    }\n"
          "    if (i == 10)\n"
          "    {\n"
          "        x = __builtin_nan(\"\");\n"
          "    }\n"
          "    if (i == 11)\n"
          "    {\n"
          "        x = -__builtin_nan(\"\");\n"
          "    }\n"
          "    return x;\n"
          "}\n"
          "static float floats(long n, int i)\n"
          "{\n"
          "    static const float f[] = { 0.0f, -0.0f, 1.5f, -2.25f, 1e-40f, -1e-40f, 3e38f, -3e38f };\n"
          "    float x = f[(unsigned long)(n + i) % 8u];\n"
          "    if (i == 8)\n"
          "    {\n"
          "        x = __builtin_inff();\n"
          "    }\n"
          "    if (i == 9)\n"
          "    {\n"
          "        x = -__builtin_inff();\n"
          "    }\n"
          "    if (i == 10)\n"
          "    {\n"
          "        x = __builtin_nanf(\"\");\n"
          "    }\n"
          "    return x;\n"
          "}\n"
          "static int calls;\n"
          "static double counted(double x)\n"
          "{\n"
          "    calls++;\n"
          "    return x;\n"
          "}\n"
          "static void classes(long n)\n"
          "{\n"
          "    for (int i = 0; i < 12; i++)\n"
          "    {\n"
          "        double x = doubles(n, i);\n"
          "        float f = floats(n, i);\n"
          "        mix(__builtin_isinf(x) + 2 * __builtin_isfinite(x) + 4 * __builtin_isnormal(x) + 8 * __builtin_issubnormal(x) + 16 * __builtin_iszero(x) +\n"
          "            32 * (__builtin_signbit(x) != 0) + 64 * __builtin_isinf_sign(x) + 1024 * __builtin_isnan(x));\n"
          "        mix(__builtin_isinf(f) + 2 * __builtin_isfinite(f) + 4 * __builtin_isnormal(f) + 8 * __builtin_issubnormal(f) + 16 * __builtin_iszero(f) +\n"
          "            32 * (__builtin_signbitf(f) != 0) + 64 * __builtin_isinf_sign(f) + 128 * (__builtin_signbit(f) != 0));\n"
          "        double a = __builtin_fabs(x);\n"
          "        float b = __builtin_fabsf(f);\n"
          "        union { double d; unsigned long u; } da = { a };\n"
          "        union { float f; unsigned int u; } fb = { b };\n"
          "        mix((long)da.u);\n"
          "        mix((long)fb.u);\n"
          "        if (__builtin_isinf(x) && __builtin_isfinite(f))\n"
          "        {\n"
          "            mix(7);\n"
          "        }\n"
          "        mix(__builtin_isinf_sign(counted(x)) + calls);\n"
          "        mix(__builtin_isnormal(1.0) + __builtin_iszero(-0.0f) + __builtin_issubnormal(0x1p-1074));\n"
          "    }\n"
          "}\n"
          "static int g;\n"
          "static void fences(long n)\n"
          "{\n"
          "    int a = 0;\n"
          "    g = (int)n;\n"
          "    __atomic_thread_fence(5);\n"
          "    a += g;\n"
          "    __atomic_thread_fence(2);\n"
          "    __atomic_signal_fence(3);\n"
          "    __c11_atomic_thread_fence(4);\n"
          "    __c11_atomic_signal_fence(5);\n"
          "    __atomic_thread_fence((int)n & 7);\n"
          "    __atomic_thread_fence(7);\n"
          "    mix(a + g);\n"
          "}\n"
          "static void alignment(long n)\n"
          "{\n"
          "    char buffer[64];\n"
          "    char* p = buffer + (n & 15);\n"
          "    long distance = __builtin_align_up(p, 16) - p;\n"
          "    mix(distance);\n"
          "    mix(__builtin_align_down(p, 8) <= p);\n"
          "    mix(__builtin_is_aligned(__builtin_align_up(p, 32), 32));\n"
          "    unsigned power = 1u << (n & 3);\n"
          "    mix(__builtin_is_aligned(buffer, power) + 2);\n"
          "    int x = (int)(n * 37 - 100);\n"
          "    unsigned u = (unsigned)n * 1000u;\n"
          "    signed char c = (signed char)(n * 29);\n"
          "    unsigned short s = (unsigned short)(n * 7919);\n"
          "    int a = 1 << (n % 5);\n"
          "    mix(__builtin_align_up(x, 8));\n"
          "    mix(__builtin_align_down(x, 16));\n"
          "    mix(__builtin_align_up(u, a));\n"
          "    mix(__builtin_align_down(u, a));\n"
          "    mix(__builtin_is_aligned(u, a));\n"
          "    mix(__builtin_align_up(c, 64));\n"
          "    mix(__builtin_align_down(c, 4));\n"
          "    mix(__builtin_align_up(s, 4096));\n"
          "    mix(__builtin_is_aligned(s, 8));\n"
          "    mix(sizeof(__builtin_align_up(c, 2)) + sizeof(__builtin_is_aligned(x, 4)) * 10);\n"
          "    mix(__builtin_align_up(x, 2147483648L));\n"
          "    long l = n * 1000003L;\n"
          "    mix(__builtin_align_up(l, a) + __builtin_align_down(l, 1L << 40));\n"
          "}\n"
          "static void overflows(long n)\n"
          "{\n"
          "    static const long v[] = { 0, 1, -1, 2147483647L, -2147483647L - 1, 4294967295L, 9223372036854775807L, -9223372036854775807L - 1, 127, -128, 255, 65535 };\n"
          "    for (int i = 0; i < 12; i++)\n"
          "    {\n"
          "        for (int j = 0; j < 12; j++)\n"
          "        {\n"
          "            long a = v[i] + (j == 11 ? n : 0);\n"
          "            long b = v[j];\n"
          "            unsigned long ua = (unsigned long)a;\n"
          "            int si;\n"
          "            long sl;\n"
          "            unsigned ui;\n"
          "            unsigned long ul;\n"
          "            signed char sc;\n"
          "            unsigned char uc;\n"
          "            short ss;\n"
          "            unsigned short us;\n"
          "            mix(__builtin_add_overflow(a, b, &si));\n"
          "            mix(si);\n"
          "            mix(__builtin_sub_overflow(a, b, &sl));\n"
          "            mix(sl);\n"
          "            mix(__builtin_mul_overflow(a, b, &sl));\n"
          "            mix(sl);\n"
          "            mix(__builtin_mul_overflow(a, b, &ui));\n"
          "            mix(ui);\n"
          "            mix(__builtin_mul_overflow(ua, b, &ul));\n"
          "            mix((long)ul);\n"
          "            mix(__builtin_mul_overflow(ua, ua, &sl));\n"
          "            mix(sl);\n"
          "            mix(__builtin_add_overflow(ua, b, &uc));\n"
          "            mix(uc);\n"
          "            mix(__builtin_sub_overflow((int)a, (unsigned)b, &sc));\n"
          "            mix(sc);\n"
          "            mix(__builtin_mul_overflow((short)a, (unsigned char)b, &ss));\n"
          "            mix(ss);\n"
          "            mix(__builtin_add_overflow((unsigned)a, (signed char)b, &us));\n"
          "            mix(us);\n"
          "            mix(__builtin_sadd_overflow((int)a, (int)b, &si));\n"
          "            mix(si);\n"
          "            mix(__builtin_ssubl_overflow(a, b, &sl));\n"
          "            mix(sl);\n"
          "            mix(__builtin_smull_overflow(a, b, &sl));\n"
          "            mix(sl);\n"
          "            mix(__builtin_uadd_overflow((unsigned)a, (unsigned)b, &ui));\n"
          "            mix(ui);\n"
          "            mix(__builtin_usubl_overflow(ua, (unsigned long)b, &ul));\n"
          "            mix((long)ul);\n"
          "            mix(__builtin_umull_overflow(ua, (unsigned long)b, &ul));\n"
          "            mix((long)ul);\n"
          "            mix(__builtin_umul_overflow((unsigned)a, (unsigned)b, &ui));\n"
          "            mix(ui);\n"
          "        }\n"
          "    }\n"
          "    int x = 9;\n"
          "    int b = n ? __builtin_add_overflow(n, 7, &x) : __builtin_mul_overflow(3, 4, &x);\n"
          "    mix(b + x + (int)sizeof(__builtin_add_overflow(7, 8, &x)));\n"
          "    mix(0 && __builtin_add_overflow(1, 2, (int*)0));\n"
          "    mix(n > 100 && __builtin_smul_overflow((int)n, 3, (int*)0));\n"
          "}\n"
          "#define K(e) _Generic((e), _Bool: 1, char: 2, signed char: 3, unsigned char: 4, short: 5, unsigned short: 6, int: 7, unsigned: 8, long: 9, unsigned long: 10, long long: 11, unsigned long long: 12, float: 13, double: 14, char*: 15, int*: 16, default: 17)\n"
          "static void types(long n)\n"
          "{\n"
          "    char buffer[16];\n"
          "    int numbers[4];\n"
          "    signed char c = 1;\n"
          "    unsigned short s = 2;\n"
          "    unsigned u = 3;\n"
          "    long long q = 4;\n"
          "    double d = 1.0;\n"
          "    float f = 2.0f;\n"
          "    int x;\n"
          "    mix(K(__builtin_align_up(c, 2)) + 20 * K(__builtin_align_down(s, 4)) + 400 * K(__builtin_align_up(u, 8)) + 8000 * K(__builtin_align_down(q, 16)));\n"
          "    mix(K(__builtin_align_up(buffer, 2)) + 20 * K(__builtin_align_down(numbers, 4)) + 400 * K(__builtin_is_aligned(numbers, 8)) + 8000 * K(__builtin_is_aligned(q, 16)));\n"
          "    mix(K(__builtin_isinf(d)) + 20 * K(__builtin_isnan(f)) + 400 * K(__builtin_signbit(d)) + 8000 * K(__builtin_isinf_sign(f)));\n"
          "    mix(K(__builtin_fabs(d)) + 20 * K(__builtin_fabsf(f)) + 400 * K(__builtin_iszero(d)) + 8000 * K(__builtin_add_overflow(1, 2, &x)));\n"
          "    mix(sizeof(__builtin_align_up(c, 2)) + 10 * sizeof(__builtin_align_down(s, 4)) + 100 * sizeof(__builtin_is_aligned(u, 8)) + 1000 * sizeof(__builtin_fabsf(f)));\n"
          "    mix(sizeof(__builtin_sadd_overflow(1, 2, &x)) + 10 * sizeof(__builtin_isnormal(f)) + 100 * sizeof(__builtin_align_up(buffer, 4)));\n"
          "    mix(__builtin_align_up(c, 64) / 3 + (__builtin_align_up(u, 8) - 9u) / 2u + __builtin_align_down(s, 2) * -1);\n"
          "    mix(n);\n"
          "}\n"
          "long run(long n)\n"
          "{\n"
          "    h = 14695981039346656037UL;\n"
          "    calls = 0;\n"
          "    classes(n);\n"
          "    fences(n);\n"
          "    alignment(n);\n"
          "    overflows(n);\n"
          "    types(n);\n"
          "    return (long)(h >> 1);\n"
          "}\n",
    },
    {
        .name = "values in vector registers that no one uses: twenty in one expression, more than there are registers",
        .argument = 5,
        .expected = INT64_C(40),
        .source =
          "long run(long x)\n"
          "{\n"
          "    double d = (double)x;\n"
          "    double sum = ((void)(d + 1.0), (void)(d + 2.0), (void)(d + 3.0), (void)(d + 4.0), (void)(d + 5.0), (void)(d + 6.0),\n"
          "                  (void)(d + 7.0), (void)(d + 8.0), (void)(d + 9.0), (void)(d + 10.0), (void)(d + 11.0), (void)(d + 12.0),\n"
          "                  (void)(d + 13.0), (void)(d + 14.0), (void)(d + 15.0), (void)(d + 16.0), (void)(d + 17.0), (void)(d + 18.0),\n"
          "                  (void)(d + 19.0), (void)(d + 20.0),\n"
          "                  d * 2.0);\n"
          "    return (long)(sum * 4.0);\n"
          "}\n",
    },
    {
        .name = "atomic stores and loads of a volatile object, a const object loaded, a pointer compared with null constants and a pointer to const, offsetof of arrays' elements, without -w (#4214, #4215, #4216)",
        .argument = 5,
        .expected = INT64_C(3880),
        .loud = true,
        .source =
          "struct T { long a; long b[3]; struct { long c[2]; } d[2]; };\n"
          "long run(long x)\n"
          "{\n"
          "    volatile long v = 0;\n"
          "    long cell = x;\n"
          "    long* p = &cell;\n"
          "    const long* c = &cell;\n"
          "    __atomic_store_n(&v, x + 1, 5);\n"
          "    __atomic_store_n(&v, __atomic_load_n(&v, 0) * 2, 0);\n"
          "    long r = __atomic_load_n(&v, 5) + __atomic_load_n(c, 5) + __atomic_fetch_add(&v, 3, 5);\n"
          "    r += (p != 0) + (p == (long*)0) * 2 + (0 == p) * 4 + (p == c) * 8;\n"
          "    return r * 100 + (long)__builtin_offsetof(struct T, d[1].c[1]) + (long)__builtin_offsetof(struct T, b[2]);\n"
          "}\n",
    },
    {
        .name = "GNU comma paste with a non-empty argument takes the argument's white space, not the body's (#4352)",
        .argument = 5,
        .expected = 5,
        .source_path = "tests/tape/comma-paste/gnu-comma-argument.c",
    },
    {
        .name = "hexadecimal, octal and binary constants made a signed type of their width, which clang keeps quiet as bit patterns (-Wconstant-conversion)",
        .argument = 1,
        .expected = -794,
        .source = "static signed char table[] = { 1, 0xe2, 0x90, 2 };\n"
                  "static short words[] = { 0x8000, 0xffff };\n"
                  "static long take(signed char c, short s)\n"
                  "{\n"
                  "    return c * 3 + s;\n"
                  "}\n"
                  "long run(long x)\n"
                  "{\n"
                  "    signed char c = 0xe2;\n"
                  "    short s = 0x8000;\n"
                  "    signed char b = 0b10010000;\n"
                  "    signed char o = (0342);\n"
                  "    signed char l = 0xe2L;\n"
                  "    int i = 0x80000000L;\n"
                  "    s += 0xffff;\n"
                  "    signed char k = (take(1, 2), 0x90);\n"
                  "    return x + c + s + b + o + l + k + (i < 0) + table[1] + table[2] + words[0] + words[1] + take(0x90, 0xfffe);\n"
                  "}\n",
        .loud = true,
    },
    {
        .name = "bit patterns as stack arguments, the eighth on: as clang, quiet (-Wconstant-conversion)",
        .argument = 1,
        .expected = -165067,
        .source = "static long take(long a, long b, long c, long d, long e, long f, long g, signed char h, short i, signed char j)\n"
                  "{\n"
                  "    return a + b + c + d + e + f + g + h * 3 + i * 5 + j * 7;\n"
                  "}\n"
                  "static long word(int a, int b, int c, int d, int e, int f, int g, short h)\n"
                  "{\n"
                  "    return a - b + c - d + e - f + g + h;\n"
                  "}\n"
                  "long run(long x)\n"
                  "{\n"
                  "    return x + take(1, 2, 3, 4, 5, 6, 7, 0xe2, 0x8001, 0x90) + word(1, 2, 3, 4, 5, 6, 7, 0xffff) + take(x, 0, 0, 0, 0, 0, 0, 0x80, 0, 0377);\n"
                  "}\n",
    },
    {
        .name = "bit patterns a macro gives, object-like or function-like, in parentheses or not, and in #if: as clang, quiet (-Wconstant-conversion)",
        .argument = 1,
        .expected = -32336,
        .source = "#define OBJ 0xe2\n"
                  "#define PAREN (0x90)\n"
                  "#define FN(x) x\n"
                  "#define FNP(x) (x)\n"
                  "#define WORD 0x8000\n"
                  "static signed char table[] = { OBJ, FN(0x90), PAREN, FNP(0xff) };\n"
                  "long run(long x)\n"
                  "{\n"
                  "    signed char a = OBJ;\n"
                  "    signed char b = PAREN;\n"
                  "    signed char c = FN(0xe2);\n"
                  "    signed char d = FNP(0x90);\n"
                  "    signed char e = FN(OBJ);\n"
                  "    short f = FN(WORD);\n"
                  "#if OBJ == 0xe2 && PAREN == 0x90 && WORD == 0x8000\n"
                  "    long g = 1000;\n"
                  "#else\n"
                  "    long g = 0;\n"
                  "#endif\n"
                  "    return x + a + b + c + d + e + f + g + table[0] + table[1] + table[2] + table[3];\n"
                  "}\n",
    },
    {
        .name = "static tables of 16 entries or more whose hexadecimal entries sit at a narrower type's edge (0x80, 0xff): the integer run takes them",
        .argument = 1,
        .expected = 92111,
        .source = "static const unsigned char bytes[] = { 0x80, 0x01, 0xff, 0xe2, 0x90, 0x7f, 0x81, 0x02, 0xc0, 0x03, 0xfe, 0x04, 0x05, 0x80, 0x06, 0xff, 0xaa, 0x55, 0x80, 0x07, 0xff, 0x08, 0x09, 0x0a, 0xb0, 0x0b, 0x0c, 0xd0, 0x0d, 0x0e, 0xf0, 0x0f, 0x10 };\n"
                  "static const unsigned short halves[] = { 0x8000, 0x0080, 0xffff, 0x00ff, 0x1234, 0x8001, 0x00e2, 0x0001, 0xfffe, 0x0002, 0x0090, 0x0003, 0xc000, 0x0004, 0x00c0, 0x0005, 0x7fff };\n"
                  "static const short signs[] = { 0x80, 0xff, 0x90, 0xe2, 0x81, 0xc0, 0xfe, 0x7f, 0x80, 0xff, 0x90, 0xe2, 0x81, 0xc0, 0xfe, 0x7f, 0x01 };\n"
                  "long run(long x)\n"
                  "{\n"
                  "    unsigned long sum = (unsigned long)x;\n"
                  "    for (unsigned long i = 0; i < sizeof bytes; i += 1)\n"
                  "    {\n"
                  "        sum = sum * 3 + bytes[i];\n"
                  "    }\n"
                  "    for (unsigned long i = 0; i < sizeof halves / sizeof halves[0]; i += 1)\n"
                  "    {\n"
                  "        sum = sum * 5 + halves[i];\n"
                  "    }\n"
                  "    for (unsigned long i = 0; i < sizeof signs / sizeof signs[0]; i += 1)\n"
                  "    {\n"
                  "        sum = sum * 7 + signs[i];\n"
                  "    }\n"
                  "    return (long)(sum % 100003);\n"
                  "}\n",
    },
    {
        .name = "decimal constants as wide as a brace's own plain or signed char element, which clang keeps quiet (#4514, -Wconstant-conversion): arrays, members, designated sub-lists, a scalar's braces, compound literals, a conditional's arms",
        .argument = 1,
        .expected = -264458,
        .source = "typedef signed char byte;\n"
                  "struct S\n"
                  "{\n"
                  "    signed char a;\n"
                  "    short b;\n"
                  "    char c[2];\n"
                  "};\n"
                  "static signed char table[] = { 1, 226, 255, -128 };\n"
                  "static char plain[] = { 200, 2 };\n"
                  "static struct S one = { 200, 40, { 128, 129 } };\n"
                  "static struct S rows[] = { { 1, 2, { 3, 255 } }, { 226, 5, { 6, 7 } } };\n"
                  "static signed char grid[2][2] = { { 1, 226 }, [1] = { [1] = 200 } };\n"
                  "static struct S named = { .a = 226, .c = { [1] = 130 } };\n"
                  "static signed char scalar = { 226 };\n"
                  "static signed char made[] = { 226 + 0, (227), +228, -(-229) };\n"
                  "enum { E = 230 };\n"
                  "static byte constants[] = { E, 231L };\n"
                  "static union { signed char c; int i; } u = { 200 };\n"
                  "static long sum(const signed char* p, unsigned long n)\n"
                  "{\n"
                  "    long s = 0;\n"
                  "    for (unsigned long i = 0; i < n; i += 1)\n"
                  "    {\n"
                  "        s = s * 3 + p[i];\n"
                  "    }\n"
                  "    return s;\n"
                  "}\n"
                  "long run(long x)\n"
                  "{\n"
                  "    signed char local[] = { (signed char)x, 226 };\n"
                  "    struct S l = { 200, 1, { 129, 3 } };\n"
                  "    signed char c = { 226 };\n"
                  "    signed char* p = (signed char[]){ 1, 226 };\n"
                  "    signed char arms[] = { x ? 226 : 1, x ? 2 : 255 };\n"
                  "    struct S* q = (struct S[]){ { 201, 2, { 202, 4 } } };\n"
                  "    long r = sum(table, 4) + plain[0] + plain[1] + one.a + one.b + one.c[0] + one.c[1];\n"
                  "    r = r * 7 + rows[0].c[1] + rows[1].a + grid[0][1] + grid[1][1] + named.a + named.c[1] + scalar;\n"
                  "    r = r * 7 + sum(made, 4) + sum(constants, 2) + u.c;\n"
                  "    r = r * 7 + sum(local, 2) + l.a + l.c[0] + c + p[1] + sum(arms, 2) + q->a + q->c[0];\n"
                  "    return r;\n"
                  "}\n",
        .loud = true,
    },
    {
        .name = "static signed char tables of 16 entries or more whose decimal entries reach 255 in their own braces (#4514): the integer run takes them",
        .argument = 1,
        .expected = -321237,
        .source = "static const signed char table[40] = { 200, 1, 129, 2, 255, 3, 128, 4, 226, 5, 144, 6, 130, 7, 250, 8, 201, 9, 140, 10,\n"
                  "                                       11, 160, 12, 170, 13, 180, 14, 190, 15, 210, 16, 220, 17, 230, 18, 240, 19, 245, 20, 254 };\n"
                  "static const signed char rows[2][20] = { { 200, 201, 202, 203, 204, 205, 206, 207, 208, 209, 210, 211, 212, 213, 214, 215, 216, 217, 218, 219 },\n"
                  "                                         { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 255, 128 } };\n"
                  "static const char plain[17] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 200 };\n"
                  "long run(long x)\n"
                  "{\n"
                  "    long s = x;\n"
                  "    for (unsigned long i = 0; i < sizeof table; i += 1)\n"
                  "    {\n"
                  "        s = (s * 3 + table[i]) % 1000003;\n"
                  "    }\n"
                  "    for (unsigned long i = 0; i < 2; i += 1)\n"
                  "    {\n"
                  "        for (unsigned long j = 0; j < 20; j += 1)\n"
                  "        {\n"
                  "            s = (s * 5 + rows[i][j]) % 1000003;\n"
                  "        }\n"
                  "    }\n"
                  "    for (unsigned long i = 0; i < sizeof plain; i += 1)\n"
                  "    {\n"
                  "        s = (s * 7 + plain[i]) % 1000003;\n"
                  "    }\n"
                  "    return s;\n"
                  "}\n",
        .loud = true,
    },
    {
        .name = "__builtin_prefetch's integer constant expressions stay on the path (#4290)",
        .argument = 5,
        .expected = 6,
        .source_path = "tests/tape/prefetch-operands/valid-controls.c",
    },
    {
        .name = "a compare-exchange of an object with itself as the expected object: a success leaves the desired value (#4294)",
        .argument = 5,
        .expected = 81,
        .source_path = "tests/tape/atomic-compare-exchange/aliased-success.c",
    },
    {
        .name = "a one-byte compare-exchange of an object with itself: a success leaves the desired value (#4294)",
        .argument = 5,
        .expected = 81,
        .source_path = "tests/tape/atomic-compare-exchange/aliased-success-narrow.c",
    },
    {
        .name = "a 16-byte compare-exchange of an object with itself: a success leaves the desired value, through cmpxchg16b (#4294)",
        .argument = 5,
        .expected = 81,
        .source_path = "tests/tape/atomic-compare-exchange/aliased-success-wide.c",
    },
    {
        .name = "a failed compare-exchange writes the object's value to the expected object, and leaves the object (#4294)",
        .argument = 5,
        .expected = 6060,
        .source_path = "tests/tape/atomic-compare-exchange/failure-scalar.c",
    },
    {
        .name = "a 16-byte compare-exchange's failure writes the object's value to the expected object, through cmpxchg16b (#4294)",
        .argument = 5,
        .expected = 6060,
        .source_path = "tests/tape/atomic-compare-exchange/failure-wide.c",
    },
    {
        .name = "a 16-byte compare-exchange's success with a separate expected object leaves that object (#4294)",
        .argument = 5,
        .expected = 99051,
        .source_path = "tests/tape/atomic-compare-exchange/success-distinct-wide.c",
    },
    {
        .name = "a tag redeclared in nested and sibling blocks: each new definition is its block's, and a closed block's binding is restored (#4378)",
        .argument = 3,
        .expected = INT64_C(641814),
        .source =
          "struct T { int a; };\n"
          "long run(long x)\n"
          "{\n"
          "    long r = (long)sizeof(struct T);\n"
          "    {\n"
          "        struct T { char c; };\n"
          "        r += (long)sizeof(struct T) * 10;\n"
          "        {\n"
          "            struct T { long d; };\n"
          "            r += (long)sizeof(struct T) * 100;\n"
          "        }\n"
          "        r += (long)sizeof(struct T) * 1000;\n"
          "    }\n"
          "    r += (long)sizeof(struct T) * 10000;\n"
          "    {\n"
          "        struct T { short s, t, u; };\n"
          "        r += (long)sizeof(struct T) * 100000;\n"
          "    }\n"
          "    return r + x * 0;\n"
          "}\n",
    },
    {
        .name = "a memcpy of exactly its destination's size stays on the path (#4293)",
        .argument = 5,
        .expected = 105,
        .source_path = "tests/tape/fortify/exact-fit.c",
        .loud = true,
    },
    {
        .name = "a memcpy with a dynamic length stays on the path (#4293)",
        .argument = 1,
        .expected = 98,
        .source_path = "tests/tape/fortify/dynamic-count.c",
        .loud = true,
    },
    {
        .name = "a memcpy into a pointer variable stays on the path (#4293)",
        .argument = 5,
        .expected = 105,
        .source_path = "tests/tape/fortify/pointer-destination.c",
        .loud = true,
    },
    {
        .name = "a strncpy of exactly its destination's size stays on the path (#4293)",
        .argument = 5,
        .expected = 102,
        .source_path = "tests/tape/fortify/strncpy-exact.c",
        .loud = true,
    },
    {
        .name = "a memcpy into a member that fits its object stays on the path (#4293)",
        .argument = 5,
        .expected = 103,
        .source_path = "tests/tape/fortify/member-whole.c",
        .loud = true,
    },
    {
        .name = "a memset of exactly a struct stays on the path (#4293)",
        .argument = 5,
        .expected = 5,
        .source_path = "tests/tape/fortify/exact-struct.c",
        .loud = true,
    },
    {
        .name = "a strcpy of a literal that fits stays on the path (#4293)",
        .argument = 5,
        .expected = 104,
        .source_path = "tests/tape/fortify/strcpy-fit.c",
        .loud = true,
    },
    {
        .name = "a strcat that fits stays on the path (#4293)",
        .argument = 5,
        .expected = 125,
        .source_path = "tests/tape/fortify/strcat-fit.c",
        .loud = true,
    },
    {
        .name = "a strcpy from an array source stays on the path (#4293)",
        .argument = 5,
        .expected = 102,
        .source_path = "tests/tape/fortify/source-array.c",
        .loud = true,
    },
    {
        .name = "a memset through a variable index stays on the path (#4293)",
        .argument = 5,
        .expected = 5,
        .source_path = "tests/tape/fortify/index-variable.c",
        .loud = true,
    },
    {
        .name = "a memset of exactly a global array stays on the path (#4293)",
        .argument = 5,
        .expected = 5,
        .source_path = "tests/tape/fortify/global-exact.c",
        .loud = true,
    },
    {
        .name = "steps inside their objects and exact fits from them stay on the path, a global's through its register address (#4507)",
        .argument = 5,
        .expected = 20,
        .source_path = "tests/tape/fortify/derived-fit.c",
        .loud = true,
    },
    {
        .name = "a static object's flexible array member initialized, and an automatic one's by an empty list (#4332)",
        .argument = 17,
        .expected = 27,
        .loud = true,
        .source_path = "tests/tape/valid-units/flexible-static.c",
    },
    {
        .name = "a static object's flexible array member initialized by a string, with braces and without (#4519)",
        .argument = 17,
        .expected = 315,
        .loud = true,
        .source_path = "tests/tape/valid-units/flexible-static-string.c",
    },
    {
        .name = "scalars in braces of their own under -w, static and automatic, narrowed (#4531)",
        .argument = 17,
        .expected = 109,
        .source_path = "tests/tape/valid-units/braced-scalars.c",
    },
    {
        .name = "the values of assignments, prefix ++, statement expressions and va_arg read, live logical operands, a record's cast to its own type and noreturn function pointers stay on the path (#4719, #4720)",
        .argument = 17,
        .expected = 177,
        .loud = true,
        .source_path = "tests/tape/valid-units/non-object-results.c",
    },
    {
        .name = "an ordinary vector's elements and a volatile vector read whole stay on the path (#4722)",
        .argument = 17,
        .expected = 75,
        .source_path = "tests/tape/volatile-vectors/kept.c",
    },
    {
        .name = "address constants, sizeof of a pointer cast, integer casts and a function's own assignments beside constant expressions stay on the path (#4714)",
        .argument = 17,
        .expected = 65,
        .loud = true,
        .source_path = "tests/tape/valid-units/constant-expressions.c",
    },
    {
        .name = "constants wider than their targets where no path reaches them, and bit patterns, stay on the path with warnings (#4530)",
        .argument = 17,
        .expected = 24,
        .loud = true,
        .source_path = "tests/tape/valid-units/width-unreached-quiet.c",
    },
    {
        .name = "const objects' reads whose conversions keep their values stay on the path with warnings (#4584)",
        .argument = 17,
        .expected = 447,
        .loud = true,
        .source_path = "tests/tape/valid-units/const-reads.c",
    },
    {
        .name = "pointer steps clang keeps quiet, a bounded array's in a static initializer too, stay on the path with warnings (#4526)",
        .argument = 17,
        .expected = 32,
        .loud = true,
        .source_path = "tests/tape/valid-units/pointer-steps.c",
    },
    {
        .name = "mode attributes clang knows, of types the path doesn't have too (#4332)",
        .argument = 17,
        .expected = 25,
        .loud = true,
        .source_path = "tests/tape/valid-units/known-modes.c",
    },
    {
        .name = "asm clobbers clang knows (#4332)",
        .argument = 17,
        .expected = 18,
        .loud = true,
        .source_path = "tests/tape/valid-units/asm-clobbers.c",
    },
    {
        .name = "file-scope names declared again as their own kind, and shadowed in a block (#4332)",
        .argument = 17,
        .expected = 41,
        .loud = true,
        .source_path = "tests/tape/valid-units/redeclarations.c",
    },
    {
        .name = "__builtin_expect's usual forms: likely, unlikely, comparisons and integers (#4332)",
        .argument = 17,
        .expected = 46,
        .loud = true,
        .source_path = "tests/tape/valid-units/expect-forms.c",
    },
    {
        .name = "128-bit constants converted to float, double and long double fold with one rounding, in static objects too (#4246)",
        .argument = 5,
        .expected = -79462472586,
        .source_path = "tests/tape/int128/float-rounding.c",
    },
    {
        .name = "a value converted to a 128-bit integer and spilled before its use, by a call, a conditional, a || or a later argument, keeps its high half (#4679)",
        .argument = 5,
        .expected = 2048,
        .source_path = "tests/tape/int128/widened-spilled.c",
        .loud = true,
    },
    {
        .name = "a narrower integer shifted by a 128-bit count known at run time, << and >> arithmetic and logical of every width and sign (#4246)",
        .argument = 5,
        .expected = 382978146,
        .source_path = "tests/tape/int128/shift-count.c",
    },
    {
        .name = "a switch on __int128 and on unsigned __int128: wider-than-64-bit cases, fallthrough, default, break and continue in a loop (#4246)",
        .argument = 5,
        .expected = 229499111,
        .source_path = "tests/tape/int128/switch.c",
        .loud = true,
    },
    {
        .name = "__int128 and unsigned __int128 bit-fields: 16-byte containers, a field crossing into a second, straddling reads and writes, signed extension, packed records and a union, byte for byte as clang lays them out (#4246)",
        .argument = 5,
        .expected = 74210073,
        .source_path = "tests/tape/int128/bit-fields.c",
    },
    {
        .name = "generic overflow builtins with a 128-bit operand or result beside narrower results and operands of the other signedness, and a typed builtin's constant 128-bit operand (#4246)",
        .argument = 5,
        .expected = 2234,
        .source_path = "tests/tape/int128/overflow.c",
        .loud = true,
    },
    {
        .name = "shifts by a 128-bit count: 128-bit operands by runtime and constant counts, narrower integers by runtime and constant 128-bit counts, and the compound forms (#4246)",
        .argument = 5,
        .expected = 25612417,
        .source_path = "tests/tape/int128/shift128.c",
        .loud = true,
    },
    {
        .name = "attributes where clang takes them silently stay on the path (#4344)",
        .argument = 5,
        .expected = 10,
        .source_path = "tests/tape/ignored-attributes/accepted.c",
        .loud = true,
    },
    {
        .name = "quiet comparison builtins of floats and doubles over zeros, infinities and NaNs, as values and conditions, their operands evaluated once in order (#4253)",
        .argument = 7,
        .expected = INT64_C(1203397079216252146),
        .loud = true,
        .source_path = "tests/tape/machine-builtins/compare.c",
    },
    {
        .name = "quiet comparison builtins of long doubles, and of a long double beside a double and a float, over zeros, infinities, a denormal and NaNs (#4252)",
        .argument = 7,
        .expected = INT64_C(5493105825423265946),
        .loud = true,
        .source_path = "tests/tape/machine-builtins/compare-long.c",
    },
    {
        .name = "__builtin_frame_address(0) and its caller's chain read from it, __builtin_return_address(0) and __builtin_thread_pointer (#4253)",
        .argument = 7,
        .expected = INT64_C(3389859480671907207),
        .loud = true,
        .source_path = "tests/tape/machine-builtins/frames.c",
    },
    {
        .name = "__builtin_clear_padding zeroes only padding bytes and bits: holes, trailing padding, bit-fields, unions, packed, nested, arrays, a long double's tail (#4253)",
        .argument = 7,
        .expected = INT64_C(4963226634214630946),
        .loud = true,
        .source_path = "tests/tape/machine-builtins/clear-padding.c",
    },
    {
        .name = "__builtin_addressof of a dereference, a member, an array, a function, a literal, a compound literal and a void dereference (#4253)",
        .argument = 7,
        .expected = INT64_C(4522731758081643543),
        .source_path = "tests/tape/machine-builtins/addressof.c",
    },
    {
        .name = "labels and cases in the scope of over-aligned locals, and their sizes in constants (#4252)",
        .argument = 1,
        .expected = 3330971,
        .loud = true,
        .source_path = "tests/tape/selfhost/overaligned-labels.c",
    },
    {
        .name = "x86 builtins of one instruction, by their builtin names and their headers' functions (#4252)",
        .argument = 1,
        .expected = 29309357532,
        .loud = true,
        .source_path = "tests/tape/selfhost/x86-leaves.c",
    },
    {
        .name = "__int128 values passed, returned and shifted by a variable count (#4252)",
        .argument = 1,
        .expected = 28035143123114656,
        .loud = true,
        .source_path = "tests/tape/selfhost/wide-values.c",
    },
    {
        .name = "objects in named sections, functions aligned past 16 and no_builtin (#4252)",
        .argument = 1,
        .expected = 15749510,
        .loud = true,
        .source_path = "tests/tape/selfhost/placed.c",
    },
    {
        .name = "named sections holding the addresses of symbols that asm labels join (#4252 with #4620)",
        .argument = 1,
        .expected = 42084002,
        .loud = true,
        .source_path = "tests/tape/selfhost/placed-labels.c",
    },
    {
        // (tests/tape/sections/writable.c: tentative objects are zero-filled PROGBITS in the section they name,
        // writable ones beside initialized and static ones, a pointer at another object of the same section in
        // a section of its own, and one aligned past its section's other members; 9630 is clang's at -O0, at
        // -O2 with -fwrapv and under its undefined-behaviour sanitizer, argument 3.)
        .name = "writable objects in a named section, tentative ones as zeros (#4245)",
        .argument = 3,
        .expected = 9630,
        .loud = true,
        .source_path = "tests/tape/sections/writable.c",
    },
    {
        // (A weak array's or function's address may be null, defined here or not: clang is silent on comparing
        // it with null and on taking it as a truth. The undefined weak array's compare is the driver programs'
        // section-bounds fixture's, linked there; the loader takes no relocation against an undefined symbol,
        // so this case defines its weaks. 1050 is clang's at -O0 and at -O2 with -fwrapv, argument 3.)
        .name = "a weak array compared with null and taken as a truth (#4245)",
        .argument = 3,
        .expected = 1050,
        .loud = true,
        .source = "__attribute__((weak)) long present[] = { 9 };\n"
                  "__attribute__((weak)) long present_fn(long v) { return v + 1; }\n"
                  "long run(long x)\n"
                  "{\n"
                  "    long total = x + (present == 0) * 10 + (present ? 100 : 2) + (present_fn == 0) * 1000;\n"
                  "    total = total * 10 + (present_fn ? 7 : 0) + present[0] + present_fn(x);\n"
                  "    return total;\n"
                  "}\n",
    },
    {
        // (pick's own parameters come first: its result's, one ending in an attribute, and the attribute after
        // pick_own's declarator, clang's own, are no definition's -Wgcc-compat, tape_cc_definition_refused.)
        .name = "definitions returning pointers to functions, with attributes after their own parameters (#4252)",
        .argument = 3,
        .expected = 44,
        .loud = true,
        .source = "static long add_one(long v)\n"
                  "{\n"
                  "    return v + 1;\n"
                  "}\n"
                  "static long (*pick(long which))(long v __attribute__((unused)))\n"
                  "{\n"
                  "    return which != 0 ? add_one : 0;\n"
                  "}\n"
                  "static long (*pick_own(long which))(long) __attribute__((no_builtin(\"memcpy\")))\n"
                  "{\n"
                  "    return which != 0 ? add_one : 0;\n"
                  "}\n"
                  "long run(long x)\n"
                  "{\n"
                  "    return pick(x)(x) * 10 + pick_own(x)(x);\n"
                  "}\n",
    },
    {
        .name = "conditionals of 128-bit integers, an integer arm widened (#4252)",
        .argument = 1,
        .expected = -24869252,
        .loud = true,
        .source_path = "tests/tape/selfhost/wide-conditional.c",
    },
    {
        .name = "__builtin_clrsb, clrsbl and clrsbll, and frame_address (#4252)",
        .argument = 3,
        .expected = 313119021611,
        .loud = true,
        .source_path = "tests/tape/selfhost/builtin-bits.c",
    },
    {
        .name = "__builtin_clrsb, clrsbl and clrsbll, and frame_address, of negative values (#4252)",
        .argument = -2,
        .expected = 3163313120022621,
        .loud = true,
        .source_path = "tests/tape/selfhost/builtin-bits.c",
    },
    {
        .name = "__builtin_clrsb, clrsbl and clrsbll, and frame_address, of zeros (#4252)",
        .argument = 0,
        .expected = 313131063631,
        .loud = true,
        .source_path = "tests/tape/selfhost/builtin-bits.c",
    },
    {
        .name = "__builtin_constant_p of parameters, const or not, in an always-inline function too (#4252)",
        .argument = 5,
        .expected = 222365,
        .loud = true,
        .source_path = "tests/tape/selfhost/constant-p-parameter.c",
    },
    {
        .name = "__builtin_constant_p of parameters, const or not, of a negative value (#4252)",
        .argument = -3,
        .expected = 222533,
        .loud = true,
        .source_path = "tests/tape/selfhost/constant-p-parameter.c",
    },
    {
        .name = "__builtin_constant_p of loads through parameters and of locals' arithmetic, as linux/swab.h's (#4252)",
        .argument = 5,
        .expected = 156540134,
        .loud = true,
        .source_path = "tests/tape/selfhost/constant-p-loads.c",
    },
    {
        .name = "__builtin_constant_p of loads through parameters, of a negative value (#4252)",
        .argument = -3,
        .expected = INT64_C(13040587898),
        .loud = true,
        .source_path = "tests/tape/selfhost/constant-p-loads.c",
    },
    {
        .name = "enumerators past INT64_MAX: an unsigned long enum, switched on, packed too (#4252)",
        .argument = 4,
        .expected = 888253010,
        .loud = true,
        .source_path = "tests/tape/selfhost/enum-past-int64.c",
    },
    {
        .name = "enumerators past INT64_MAX, of a negative value (#4252)",
        .argument = -3,
        .expected = 888250515,
        .loud = true,
        .source_path = "tests/tape/selfhost/enum-past-int64.c",
    },
    {
        .name = "atomic min and max, old and new values, signed and unsigned, 4 and 8 bytes (#4252)",
        .argument = 4,
        .expected = INT64_C(15032398927),
        .loud = true,
        .source_path = "tests/tape/selfhost/atomic-min-max.c",
    },
    {
        .name = "atomic min and max of a negative value (#4252)",
        .argument = -3,
        .expected = INT64_C(34359751643),
        .loud = true,
        .source_path = "tests/tape/selfhost/atomic-min-max.c",
    },
    {
        .name = "atomic min and max of a value above the objects' (#4252)",
        .argument = 9,
        .expected = INT64_C(15032398932),
        .loud = true,
        .source_path = "tests/tape/selfhost/atomic-min-max.c",
    },
    {
        .name = "stores of locals to integer members through pointers, the -Wall variant's bytes too (#4745)",
        .argument = 5,
        .expected = INT64_C(154514438014),
        .loud = true,
        .source_path = "tests/tape/wall/member-stores.c",
    },
    {
        .name = "stores of locals to integer members through pointers, of a negative value (#4745)",
        .argument = -3,
        .expected = INT64_C(-91893750402),
        .loud = true,
        .source_path = "tests/tape/wall/member-stores.c",
    },
    {
        .name = "128-bit integers passed for parameters of other integer types (#4252)",
        .argument = 5,
        .expected = INT64_C(-4501733759015505012),
        .loud = true,
        .source_path = "tests/tape/selfhost/wide-arguments.c",
    },
    {
        .name = "128-bit integers of a negative value passed for parameters of other integer types (#4252)",
        .argument = -3,
        .expected = INT64_C(2701040169584429352),
        .loud = true,
        .source_path = "tests/tape/selfhost/wide-arguments.c",
    },
    {
        .name = "GNU range designators in static tables of scalars (#4252)",
        .argument = 5,
        .expected = 314584410,
        .loud = true,
        .source_path = "tests/tape/selfhost/range-designators.c",
    },
    {
        .name = "GNU range designators in static tables of scalars, read at other indexes (#4252)",
        .argument = -3,
        .expected = 314584532,
        .loud = true,
        .source_path = "tests/tape/selfhost/range-designators.c",
    },
    {
        .name = "__builtin_add_overflow, sub and mul of 128-bit integers at their edges (#4252)",
        .argument = 1,
        .expected = 804250730671904370,
        .loud = true,
        .source_path = "tests/tape/selfhost/overflow-wide.c",
    },
    {
        .name = "__builtin_add_overflow, sub and mul of 128-bit integers at their edges, of other signs (#4252)",
        .argument = -1,
        .expected = 5862702931828741009,
        .loud = true,
        .source_path = "tests/tape/selfhost/overflow-wide.c",
    },
    {
        .name = "C99 inline definitions after inline declarations of their names, as BUSTER_ELSEWHERE makes them (#4252)",
        .argument = 5,
        .expected = 6,
        .loud = true,
        .source = "inline __attribute__((noinline)) long twice(long x);\ninline __attribute__((noinline)) __attribute__((unused)) long thrice(long x);\n"
                  "long run(long x)\n{\n    return x + 1;\n}\ninline __attribute__((noinline)) long twice(long x)\n{\n    return x * 2;\n}\n"
                  "inline __attribute__((noinline)) long thrice(long x)\n{\n    return x * 3;\n}\n",
    },
    {
        .name = "an unused deprecated typedef stays on the path (#4252: clang's avx512bf16intrin.h has one)",
        .argument = 5,
        .expected = 5,
        .loud = true,
        .source = "typedef int T __attribute__((deprecated));\nlong run(long x)\n{\n    return x;\n}\n",
    },
    {
        .name = "typeof of expressions and type names: declarations, casts, compound literals, sizeof (#4249)",
        .argument = 5,
        .expected = 1688,
        .source_path = "tests/tape/typeof/expressions.c",
        .loud = true,
    },
    {
        .name = "__auto_type at file scope, in blocks, a for statement's head and statement expressions, after storage classes and qualifiers (#4249)",
        .argument = 5,
        .expected = 8844354,
        .source_path = "tests/tape/typeof/auto-type.c",
        .loud = true,
    },
    {
        .name = "typeof's operands not evaluated, their effects unquestioned, __auto_type's initializers once (#4249)",
        .argument = 5,
        .expected = 2058,
        .source_path = "tests/tape/typeof/unevaluated.c",
        .loud = true,
    },
    {
        .name = "typeof's operands and __auto_type's initializers longer than a small unit's window (#4249)",
        .argument = 5,
        .expected = 4837,
        .source_path = "tests/tape/typeof/long-operands.c",
    },
    {
        .name = "__auto_type's pointer (a const one among them), function and array declarators, parentheses around the name and its pointers nested, several suffixes, several declarators (a later declarator naming an earlier one's object among them), attributes and _Alignas before it, names of its spelling that aren't its object (#4622, #4623)",
        .argument = 5,
        .expected = 3644838008,
        .source_path = "tests/tape/typeof/declarators.c",
        .loud = true,
    },
    {
        .name = "typeof of a value that is no object is unqualified: unary + and -, a comma, postfix ++ and --, a qualified cast, a statement expression (#4683)",
        .argument = 5,
        .expected = 63052,
        .source_path = "tests/tape/typeof/rvalue-qualifiers.c",
        .loud = true,
    },
    {
        .name = "typeof inside a declaration's specifiers: enumerators' values, members' types, typeofs of type names inside typeof's (#4622)",
        .argument = 5,
        .expected = 1429459,
        .source_path = "tests/tape/typeof/nested.c",
        .loud = true,
    },
    {
        .name = "bit-fields' conversions: a signed field of an 8-byte unit made unsigned and widened, a floating, long double or 128-bit value stored to a wide or unsigned field (#4681, #4682)",
        .argument = 5,
        .expected = 920424855,
        .source_path = "tests/tape/bitfield-conversions/conversions.c",
        .loud = true,
    },
    {
        .name = "typeof of an expression after qualifiers in a cast, a compound literal, sizeof and _Alignof, two qualifiers in sizeof and _Alignof among them (#4622)",
        .argument = 5,
        .expected = 860,
        .source_path = "tests/tape/typeof/qualified-casts.c",
        .loud = true,
    },
    {
        .name = "typeof of an expression in a parameter's type: definitions and declarations, pointers, qualifiers, several in one list, a nested function pointer's, a typedef's function type, chains and an unnamed parameter (#4622)",
        .argument = 5,
        .expected = 113931,
        .source_path = "tests/tape/typeof/parameters.c",
        .loud = true,
    },
    {
        .name = "typeof of an expression and of a chain of type names in _Generic associations' types, pointers among them (#4622)",
        .argument = 5,
        .expected = 237951,
        .source_path = "tests/tape/typeof/generic.c",
        .loud = true,
    },
    {
        .name = "nullability qualifiers after __auto_type, bare and after its pointer, in all three spellings, with const pointers and a function-pointer declarator (#4622)",
        .argument = 5,
        .expected = 1255,
        .source_path = "tests/tape/typeof/nullability.c",
        .loud = true,
    },
    {

        .name = "__auto_type and typeof of an expression in a statement expression after an attribute, _Alignas, qualifiers, storage and __extension__, several declarators deducing one type (#4622)",
        .argument = 5,
        .expected = 312600,
        .source_path = "tests/tape/typeof/statement-leads.c",
        .loud = true,
    },
    {
        .name = "declarations' array sizes the folder leaves to the expression's engine: _Generic, declarators, strings, functions (#4244)",
        .argument = 5,
        .expected = 1009483,
        .source_path = "tests/tape/type-constants/engine.c",
        .loud = true,
    },
    {
        .name = "constants inside specifiers the folder folds: enumerators, bit-fields, attributes, members' arrays (#4244)",
        .argument = 5,
        .expected = 42552560070,
        .source_path = "tests/tape/type-constants/specifiers.c",
        .loud = true,
    },
    {
        // (#4866: the folder skipped a sum's operand to the parenthesis, `, 1` too; now it takes a literal or a named
        // integer after a complete object's pointer, and leaves the rest to the engine.)
        .name = "sizeof of a pointer's sum in array sizes: a literal, a named integer, an enumerator, a character, a comma the engine reads",
        .argument = 5,
        .expected = 17701,
        .source = "enum { E = 3 };\nint b[4];\nlong run(long x)\n{\n    long* p = &x;\n    int n = 2;\n    int a[sizeof(p + 1, 1)];\n"
                  "    int c[sizeof((b + 1 + 2)[0])];\n    char d[sizeof((p + n)[0])];\n    char e[sizeof((p - E)[1]) + sizeof(p + 'a')];\n"
                  "    return x + 1000 * (long)sizeof a + 100 * (long)sizeof c + 10 * (long)sizeof d + (long)sizeof e;\n}\n",
        .loud = true,
    },
    {
        .name = "variable length arrays: blocks in loops given back at their ends, break and continue, typedefs, parameters, gotos (#4244)",
        .argument = 5,
        .expected = 1880224820,
        .source_path = "tests/tape/variable-length-arrays/scopes.c",
        .loud = true,
    },
    {
        .name = "type names' variable length arrays and pointers to them: evaluation, runtime stride, sizeof of a dereference (#4244)",
        .argument = 5,
        .expected = 609,
        .source_path = "tests/tape/variable-length-arrays/type-names.c",
        .loud = true,
    },
    {
        .name = "__builtin_alloca: odd sizes 16-aligned, a loop's pile up, a block's usable past it, a goto past and out, stack arguments never overwriting one, sizeof unevaluated (#4253)",
        .argument = 5,
        .expected = INT64_C(5753322474448845927),
        .source_path = "tests/tape/library-builtins/alloca.c",
        .loud = true,
    },
    {
        .name = "__builtin_alloca_with_align and the uninitialized allocas: addresses rounded up to the alignment in bits past 16 bytes, as clang and the full pipeline round them (#4253)",
        .argument = 5,
        .expected = INT64_C(2981928978354690235),
        .source_path = "tests/tape/library-builtins/alloca-align.c",
        .loud = true,
    },
    {
        .name = "array sizes whose constant condition skips an operand: variable where it isn't a constant, constant where it is (#4671)",
        .argument = 5,
        .expected = 318165,
        .source_path = "tests/tape/folded-sizes/skipped.c",
        .loud = true,
    },
    {
        .name = "a signed int or long in memory, through a register or an over-aligned local's slot, converted to floating after a spill (#4676)",
        .argument = 5,
        .expected = 7665,
        .source_path = "tests/tape/not-a-place/int-memory-to-float.c",
        .loud = true,
    },
    {
        .name = "complex floating layout, union CMPLX, ABI pass/return, arithmetic, compare, casts (#4596)",
        .argument = 3,
        .expected = 1016,
        .source =
            "#define MK(t, x, y) ((union { _Complex t z; t xy[2]; }){ .xy = { (x), (y) } }.z)\n"
            "#define IM(t, v) ((union { _Complex t z; t xy[2]; }){ .z = (v) }.xy[1])\n"
            "struct S { char c; _Complex float value; char d; };\n"
            "static float _Complex f_add(float _Complex a, float _Complex b) { return a + b; }\n"
            "static double _Complex d_sub_conj(double _Complex a, double _Complex b) { return ~(a - b); }\n"
            "static long double _Complex ld_scale(long double _Complex a, long double s) { return (a * s) / 2.0L; }\n"
            "static double _Complex d_spill(double _Complex a, double _Complex b, double _Complex c, double _Complex d, double _Complex e)\n"
            "{\n"
            "    return (a + b) + (c + d) + e;\n"
            "}\n"
            "static double _Complex g_init = 5.0;\n"
            "long run(long x)\n"
            "{\n"
            "    float _Complex cf = f_add(MK(float, (float)x, 4.0f), MK(float, 1.0f, -2.0f));\n"
            "    double _Complex cd = d_sub_conj(MK(double, 10.0, 7.0), (double _Complex)cf);\n"
            "    long double _Complex cl = ld_scale(MK(long double, 6.0L, 8.0L), 3.0L);\n"
            "    double _Complex sp = d_spill(MK(double, 1, 2), MK(double, 3, 4), MK(double, 5, 6), MK(double, 7, 8), MK(double, 9, 10));\n"
            "    double _Complex zero = MK(double, 0.0, 0.0);\n"
            "    double _Complex neg = -g_init;\n"
            "    int ok = (sizeof(struct S) == 16) && (_Alignof(float _Complex) == 4) && (_Alignof(double _Complex) == 8) && (_Alignof(long double _Complex) == 16);\n"
            "    ok = ok && (zero == 0) && !(zero != 0) && !((_Bool)zero) && ((_Bool)MK(double, 0.0, 1.0));\n"
            "    ok = ok && (cl == MK(long double, 9.0L, 12.0L)) && (neg == MK(double, -5.0, 0.0));\n"
            "    ok = ok && ((int)(double)cd == 6) && ((int)IM(double, cd) == -5);\n"
            "    ok = ok && ((int)(double)sp == 25) && ((int)IM(double, sp) == 30);\n"
            "    return ok ? 1000 + (long)sizeof(struct S) : -1;\n"
            "}\n",
        .loud = true,
    },
    {
        .name = "a goto back out of a variable length array's scope restores the stack pointer (#4641)",
        .argument = 5,
        .expected = 2,
        .source =
            "long run(long x)\n"
            "{\n"
            "    long k = 0;\n"
            "again:;\n"
            "    long a[x + 1];\n"
            "    a[0] = k;\n"
            "    if (++k < 3)\n"
            "        goto again;\n"
            "    return a[0];\n"
            "}\n",
    },
    {
        .name = "a goto back from a nested VLA block to an outer non-VLA label (#4641)",
        .argument = 5,
        .expected = 15,
        .source =
            "long run(long x)\n"
            "{\n"
            "    long acc = 0;\n"
            "    long n = x;\n"
            "top:\n"
            "    if (n <= 0)\n"
            "        return acc;\n"
            "    {\n"
            "        long buf[n + 1];\n"
            "        buf[n] = n;\n"
            "        acc += buf[n];\n"
            "        n -= 1;\n"
            "        goto top;\n"
            "    }\n"
            "}\n",
    },
    {
        .name = "non-prototype declaration and call under -w (#4641)",
        .argument = 7,
        .expected = 21,
        .source =
            "static long helper();\n"
            "static long caller(long x)\n"
            "{\n"
            "    return helper(x, x + 7);\n"
            "}\n"
            "static long helper(long a, long b)\n"
            "{\n"
            "    return a + b;\n"
            "}\n"
            "long run(long x)\n"
            "{\n"
            "    return caller(x);\n"
            "}\n",
    },
    {
        .name = "sizeof of a 1D variable length array type name (#4641)",
        .argument = 5,
        .expected = 309,
        .source =
            "struct Item { unsigned int idx; char *name; };\n"
            "long run(long x)\n"
            "{\n"
            "    unsigned int n = (unsigned int)x;\n"
            "    long a = (long)sizeof(struct Item[n + 1]) + (long)sizeof(char[n + 3]) + (long)sizeof(int[n * 2]);\n"
            "    long b = (long)sizeof(long[x + 1]) + (long)sizeof(struct { char c[3]; }[n + 2]);\n"
            "    return a + b + (long)sizeof(struct Item[n + 1]);\n"
            "}\n",
    },
    {
        .name = "pointer to a 1D variable length array subscript and arithmetic (#4641)",
        .argument = 6,
        .expected = 302,
        .source =
            "static long stride_sum(void *base, unsigned long count, unsigned long width)\n"
            "{\n"
            "    char (*p)[width] = base;\n"
            "    long sum = 0;\n"
            "    for (unsigned long i = 0; i < count; i++)\n"
            "    {\n"
            "        sum += (unsigned char)p[i][0] + (unsigned char)p[i][width - 1];\n"
            "    }\n"
            "    char (*q)[width] = p + (count - 1);\n"
            "    sum += (unsigned char)(*q)[0] + (long)sizeof(char[width]);\n"
            "    return sum;\n"
            "}\n"
            "long run(long x)\n"
            "{\n"
            "    unsigned char buf[64];\n"
            "    for (int i = 0; i < 64; i++) buf[i] = (unsigned char)(i + 1);\n"
            "    long a[x + 1];\n"
            "    long (*ap)[x + 1] = &a;\n"
            "    (*ap)[0] = x * 10;\n"
            "    return stride_sum(buf, 5, (unsigned long)x) + a[0] + (long)sizeof(a);\n"
            "}\n",
    },
    {
        .name = "native _Complex float, double, and long double operations, layout, and local ABI calls (#4641)",
        .argument = 5,
        .expected = 187,
        .source_path = "tests/tape/complex/operations.c",
        .loud = true,
    },
    {
        .name = "character pointers and integers added to, with the literals clang keeps quiet for (-Wstring-plus-char controls, #4729)",
        .argument = 5,
        .expected = 855,
        .source_path = "tests/tape/string-plus-char/controls.c",
        .loud = true,
    },
    {
        .name = "an argument that is one macro call nested 200 deep, handed down by range (#4369)",
        .argument = 5,
        .expected = 45,
        .source_path = "tests/tape/nested-macros/deep-id.c",
    },
    {
        .name = "vector literals' lists of 64 zeros or names read ahead across the windows' edges, filled or stored by element (#3817)",
        .argument = 5,
        .expected = INT64_C(1735568019735171120),
        .source_path = "tests/tape/vector-fills/windows.c",
    },
    {
        .name = "while, do and for inside statement expressions, with break and continue, beside the values around them (#4243)",
        .argument = 5,
        .expected = INT64_C(1939188954329581090),
        .source_path = "tests/tape/stmt-expr-loops/loops.c",
    },
