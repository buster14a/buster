// std: c++11 c++17 gnu++23
// Two tokens that make no token together.
#define CAT(a, b) a ## b
int CAT(a, +) b;
