// #3601 m19659 and m19826: repeated int in the outer constant-expression type.
enum { bytes = sizeof(int int (*)(int, int)) };
