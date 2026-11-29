// #3601 m20019: an object alias declaration must have extern.
int object;
int alias __attribute__((alias("object")));
