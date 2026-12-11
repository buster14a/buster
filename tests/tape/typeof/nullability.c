// Nullability qualifiers after __auto_type (#4622): bare (`__auto_type _Nullable p`) and after its pointer
// (`__auto_type *_Nullable p`), in all three spellings, with a const pointer and a function-pointer declarator, at
// file scope, several declarators and in a statement expression.
struct obj { long v; };
static struct obj o = { 7 };
static struct obj second = { 11 };
static long fn2(long z) { return z * 3; }
__auto_type _Nullable file_pointer = &o;
__auto_type *_Nonnull file_other = &second;

long run(long x)
{
    __auto_type _Nullable a = &o;              // struct obj*
    __auto_type _Nonnull b = &second;
    __auto_type _Null_unspecified c = &o;
    __auto_type *_Nullable d = &o;             // struct obj*
    __auto_type *_Nonnull e = &second;
    __auto_type *_Null_unspecified f = &o;
    __auto_type _Nullable const g = &o;        // struct obj* const
    __auto_type *_Nullable const h = &o;
    __auto_type *const _Nullable i = &o;
    __auto_type (*_Nullable fp)(long) = fn2;   // long (*)(long)
    __auto_type _Nullable pa = &o, pb = &o;
    __auto_type nested = ({ __auto_type _Nullable np = &o; np; });
    return (a->v + b->v + c->v + d->v + e->v + f->v + g->v + h->v + i->v + fp(x) + pa->v + pb->v + nested->v +
            file_pointer->v + file_other->v) * 10 + x;
}
