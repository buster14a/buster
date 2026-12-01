#define prefix 7
#define PASS(x) x
#define EMPTY(x)
int prefix\u2603tail = 1;
int named\N{SNOWMAN}tail;
PASS(prefix\u2603tail)
EMPTY(ignored\u2603argument)
#define BODY prefix\u2603tail
BODY
#if 0
int skipped\u2603name;
#endif
int number = 1\u2603suffix;
