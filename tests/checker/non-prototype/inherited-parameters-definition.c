// #4603: an unprototyped declaration that inherited a prototype's parameters, before a K&R definition, gets the
// declaration form "conflicting with a subsequent definition".
int mine(int);
int mine();
int mine(a) int a; { return a; }
