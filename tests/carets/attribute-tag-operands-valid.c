struct Record { int field; };
static void destroy(void *p) { (void)p; }

#pragma clang diagnostic ignored "-Wignored-attributes"
void *first(void) __attribute__((malloc(destroy, sizeof(struct Record *) - 7)));
[[gnu::malloc(destroy, sizeof(struct New *) - 7)]] void *second(void);
[[gnu::malloc(destroy, sizeof(struct Record[1]) / sizeof(struct Record))]] void *third(void);
struct New { char storage; };
int f(void) { return sizeof(struct New); }
