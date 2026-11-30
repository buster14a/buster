struct Record;
typedef struct Record Arg;
typedef const struct Record ConstArg;
struct Record;
union Other;
enum Tag;
extern Arg record;
extern ConstArg qualified;
extern union Other other;
extern enum Tag incomplete_enum;
extern void incomplete_void;

void fixed(Arg);
void fixed_const(const struct Record);
void takes_int(int);
void variadic(int, ...);
void pointer(struct Record *);

void calls(Arg *p)
{
    void (*indirect)(Arg) = fixed;
    fixed((record));
    fixed(1);
    fixed(other);
    fixed_const(qualified);
    takes_int(record);
    variadic(0, qualified);
    variadic(0, other);
    variadic(0, incomplete_enum);
    variadic(0, incomplete_void);
    variadic(0, (record));
    variadic(0, *(Arg *)p);
    indirect(record);
    pointer(&record);
}

struct Record { int value; };
void after_completion(void) { fixed(record); }
