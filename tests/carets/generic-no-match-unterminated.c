int f(int x){return _Generic(x,long:1,short:2);}
int g(int x){_Generic(x,long:1,short:x);
