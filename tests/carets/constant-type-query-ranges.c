struct Forward;
typedef struct Forward Alias;
struct Complete { int value; };

int known_size[sizeof(struct Complete)];
int known_alignment[__alignof__(struct Complete)];

#if defined(QUERY_ALIAS)
int incomplete[sizeof(Alias)];
#elif defined(QUERY_ALIGNMENT)
int incomplete[_Alignof(struct Forward)];
#elif defined(QUERY_EXPRESSION)
extern int unknown_size[];
int incomplete[sizeof(unknown_size)];
#elif defined(QUERY_MACRO)
#define TYPE_SIZE(T) sizeof(T)
int incomplete[TYPE_SIZE(struct Forward)];
#elif !defined(QUERY_VALID_ONLY)
int incomplete[sizeof(struct Forward) + unknown_bound];
#endif
