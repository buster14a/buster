// std: c++14 c++17 c++20 c++23
// Macros whose arguments paste, make strings of or name other macros: what the argument becomes, and when.
#define CAT(a, b) a ## b
#define CAT2(a, b) CAT(a, b)

// A pasted name is replaced before the macro that gets it uses it (#6207).
#define SEQ_int 1)(
#define ONE(_) TWO
#define TWO(_) THREE
#define P_ONE 11
#define P_TWO 12
#define P_THREE 13
#define COUNT(seq) CAT2(P_, ONE seq)
#define COUNT_OF(x) COUNT((SEQ_ ## x))
#define COUNT_WRITTEN(x) COUNT((SEQ_int))
#define SEQUENCE (SEQ_int)
COUNT_OF(int) COUNT_WRITTEN(int) COUNT(SEQUENCE) COUNT((SEQ_int));
#define NAME_int value
#define FIELD(x) CAT2(NAME_ ## x, _1)
#define OPS_int (3, 4)
#define SUB(a, b) ((a) - (b))
#define CALL(f, args) f args
#define USE(x) CALL(SUB, OPS_ ## x)
#define SECOND(a, b, ...) b
#define PROBE(x) SECOND(x 1, 0)
#define COMMA_int ,
#define HAS_COMMA(x) PROBE(COMMA_ ## x)
FIELD(int) USE(int) HAS_COMMA(int) HAS_COMMA(char);
#define VAR_typename typename...
#define SEQ_typename typename)(
#define VARIADIC_1(x) x ## N...
#define VARIADIC_2(x) VAR_ ## x ## N
#define SIZE(seq) CAT2(SIZE_, S_0 seq)
#define S_0(_) S_1
#define S_1(_) S_2
#define SIZE_S_1 1
#define SIZE_S_2 2
#define MAKE(sequence, x) MAKE_I(SIZE(sequence), x)
#define MAKE_I(count, x) MAKE_II(count, x)
#define MAKE_II(count, x) VARIADIC_ ## count(x)
#define ENUM_PARAMS(x) x ## 0, MAKE((SEQ_ ## x), x)
template <ENUM_PARAMS(typename T)> struct variant;
variant<ENUM_PARAMS(T)>;

// A paste that makes no token is only an error in a call that is made: DROP leaves one out, and CAT isn't called again in its own result.
#define NO_TOKEN (CAT((), ()))
#define NO_TOKEN_EITHER DROP(CAT(name, ()), kept)
#define DROP(a, b) b
CAT(call, CAT(NO_TOKEN)) NO_TOKEN_EITHER DROP(NO_TOKEN, too);

// 31 and 32 operands with one more behind them: the plan's `##` can have 32. And nothing is left of all operands.
#define KEEP(x) x
#define LONG_31(x, y) CAT2(x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x, _1) KEEP(x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x)
#define LONG_32(x, y) CAT2(x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y, _1) KEEP(x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y)
#define pqpqpqpqpqpqpqpqpqpqpqpqpqpqpqp long_31
#define pqpqpqpqpqpqpqpqpqpqpqpqpqpqpqpq long_32
LONG_31(p, q) LONG_31(p, r) LONG_31(, ) LONG_31(p, );
LONG_32(p, q) LONG_32(p, r) LONG_32(, ) LONG_32(, q);

// A string that # makes takes a prefix and a suffix.
#define S(op) #op##_sr, #op ## _sr, L ## #op, u8 ## #op ## _sr, #op ## sv
#define Q(op) op ## _sr
S(==) S(a b) S("x\n") S() Q("abc") Q('a') Q(12) Q(1.5);
#define NESTED(op) S(op) Q(#op)
NESTED(<) NESTED(a  b);
CAT(12, _km) CAT("x", s) CAT(R, "(a)") CAT(u8R, "(\"\n)") CAT('c', _z) CAT(1'0, 00_q) CAT(-, >) CAT(<, <=) CAT(&, &);

// More than 64 parameters, which [implimits] asks for.
#define P66(p0, p1, p2, p3, p4, p5, p6, p7, p8, p9, p10, p11, p12, p13, p14, p15, p16, p17, p18, p19, p20, p21, p22, p23, \
    p24, p25, p26, p27, p28, p29, p30, p31, p32, p33, p34, p35, p36, p37, p38, p39, p40, p41, p42, p43, p44, p45, p46, p47, \
    p48, p49, p50, p51, p52, p53, p54, p55, p56, p57, p58, p59, p60, p61, p62, p63, p64, NAME, ...) NAME
#define GET(...) P66(__VA_ARGS__, 66, 65, 64, 63, 62, 61, 60, 59, 58, 57, 56, 55, 54, 53, 52, 51, 50, 49, 48, 47, 46, 45, \
    44, 43, 42, 41, 40, 39, 38, 37, 36, 35, 34, 33, 32, 31, 30, 29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17, 16, 15, \
    14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0)
GET(a) GET(a, b, c) GET(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20);

// Constants of every width in a macro's body and argument.
#define BIG 0xffffffffffffffffL, 0x8000000000000000LL, 01777777777777777777777L, 0x7fffffffffffffffL, 0xffffffff, 4294967296
#define ID(x) x
BIG ID(0xaaaaaaaaaaaaaaaaLL) ID(0xaaaa'aaaa'aaaa'aaaaLL) 0xaaaa'aaaa'aaaa'aaaaLL 0xffff'ffffL 1'000 0b1'1LL 1'0.5f 1'0e1'0;
