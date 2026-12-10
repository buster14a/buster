int f(int x){int y=1;return _Generic(x,long:x<<40,short:x<<-1,unsigned:x<<(40+1),signed char:(y<<=40))+y;}
