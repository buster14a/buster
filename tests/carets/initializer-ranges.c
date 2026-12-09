// #4635: -Wmany-braces-around-scalar-init ranges the braced list, and -Wconstant-conversion the converted expression
// beside the declaration's name, as clang's.
int x = {{1}};
int k = {{{1}}};
int g(int a) { char c = 300; char d = (300); char e = -300; char f = a ? 300 : 1; char h = (char)0 + 300; c = 300 + 1; return a + c + d + e + f + h; }
char file = 300;
