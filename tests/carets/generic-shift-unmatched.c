int f(int x){return _Generic(x,int:40,default:1<<40);}
int g(int x){(void)_Generic(x,long:1<<41,short:x);return 0;}
