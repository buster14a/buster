int f(int x){return _Generic(x,long:1<<-1,short:1<<40+1,default:0);}
long g(long x){return _Generic(x,int:1<<-1,short:1<<40+1);}
