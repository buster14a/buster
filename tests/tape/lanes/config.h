// A header whose text depends on names the unit that includes it defines or not (#4686): an argument's name that a #
// or ## takes after its pre-expansion (the Linux kernel's IS_ENABLED), an #undef of a name, and `unix`, which the
// predefined macros give without an underscore. A lane's record of it made in one unit must not be replayed for the
// other.
#define CONFIG_STR_(x) #x
#define CONFIG_STR(x) CONFIG_STR_(x)
#define CONFIG_PICK(a, b, ...) b
#define CONFIG_COMMA_1 ,
#define CONFIG_CAT_(a, b) a##b
#define CONFIG_CAT(a, b) CONFIG_CAT_(a, b)
#define CONFIG_IS__(...) CONFIG_PICK(__VA_ARGS__, 0)
#define CONFIG_IS_(c) CONFIG_IS__(c 1, 0)
#define CONFIG_IS(x) CONFIG_IS_(CONFIG_CAT(CONFIG_COMMA_, x))
static const char config_version[] = "v" CONFIG_STR(VERSION_MAJOR) "." CONFIG_STR(VERSION_MINOR);
static const int config_feature = CONFIG_IS(FEATURE);
#undef FAST
#ifdef unix
static const int config_unix = 1;
#else
static const int config_unix = 0;
#endif
