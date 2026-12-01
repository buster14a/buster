#define CAT(a, b) a ## b
#define TEXT(a) #a

const char date[] = __DATE__;
const char time[] = __TIME__;
const char text[] = TEXT(two words);
enum { line_number = __LINE__, zero = __COUNTER__, one = __COUNTER__ };
_Pragma("clang diagnostic ignored \"-Wunused-variable\"")
int good __attribute__((mode(QI)));
int bad __attribute__((mode(sizeof CAT(m, y))));
int next = CAT(u, z);
