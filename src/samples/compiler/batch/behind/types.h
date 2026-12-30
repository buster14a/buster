// No include guard: each #include gives the types that the text in front of it asks for.
#if defined(NEED_LENGTH) && !defined(HAS_LENGTH)
typedef unsigned long length_t;
#define HAS_LENGTH
#endif
#if defined(NEED_PLACE) && !defined(HAS_PLACE)
typedef long place_t;
#define HAS_PLACE
#endif
#if defined(NEED_LETTER) && !defined(HAS_LETTER)
typedef int letter_t;
#define HAS_LETTER
#endif
#if defined(NEED_BYTE) && !defined(HAS_BYTE)
typedef unsigned char byte_t;
#define HAS_BYTE
#endif
#if defined(NEED_REAL) && !defined(HAS_REAL)
typedef double real_t;
#define HAS_REAL
#endif
