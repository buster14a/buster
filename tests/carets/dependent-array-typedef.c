struct Record { int present; } record;

#ifdef VALID_ONLY
typedef int Ordinary[];
Ordinary ordinary = {1, 2};

int valid_bounds(struct Record value)
{
    typedef int Array[value.present];
    typedef const Array Alias;
    int array[value.present];
    Alias *pointer = 0;
    return sizeof(*pointer) == sizeof(array);
}
#else
typedef int Array[record.absent], Sibling;
Sibling sibling = 1;
Array object = "text";
extern Array external = {2};
Array *pointer = 3;
typedef const Array Qualified;
typedef Qualified *Pointer;
typedef Pointer Alias;
Alias alias = 4;
Array nested[2];
typedef Array Return(void);
typedef int Parameter(Array);
Parameter *callback;
int prototype(Array argument);
struct Aggregate { Array error_dependent; int complete; } aggregate;
typedef __typeof__(sizeof(Array)) SizeQuery;
SizeQuery recovered_query;
enum { Recovered = sizeof(Array) };
int dependent_bound[sizeof(Array)];
int later = missing;

void uses(void)
{
    Array local;
    typedef Array Local;
    extern Local block_external = {2};
    Local initialized = missing_initializer;
    (void)sizeof(Array);
    (void)sizeof(int (*)[sizeof(Array)]);
    (void)(Array *)0;
    (void)(pointer == 7);
    (void)(local[0] + missing_index);
    (void)(prototype(object) + missing_call);
    (void)(sibling + initialized[0]);
}

void ordinary_conversion(void)
{
    Sibling scalar = (void *)0;
    (void)scalar;
}

typedef void InvalidElement[record.absent];
int after_invalid_element = missing_after_element;
#endif
