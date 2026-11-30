struct Opaque;
struct Opaque *forward(struct Opaque *);
struct Record;
void fixed(struct Record);
void variadic(int, ...);
struct Record { int value; };
typedef struct Record Result;

Result make(struct Record source, struct Opaque *opaque)
{
    fixed(source);
    variadic(1, source, forward(opaque));
    return source;
}
