// typeof's operands and an __auto_type's initializer longer than a small unit's window (512 new tokens), so that a
// window ends inside each wherever it starts: the frames hold the tokens from the construct's first (#4249).
#define T10 + 0 + 0 + 0 + 0 + 0 + 0 + 0 + 0 + 0 + 0
#define T100 T10 T10 T10 T10 T10 T10 T10 T10 T10 T10
#define T300 T100 T100 T100

long run(long x)
{
    __typeof__(x T300) a = x;
    __auto_type b = (int)x T300;
    long c = (__typeof__((char)x T300))x + (long)sizeof(__typeof__((short)x T300));
    long d = ({ __auto_type e = x * 2 T300; e + (long)sizeof(e); });
    return a + b + c + d + (long)sizeof(a) * 100 + (long)sizeof(b) * 1000;
}
