int object;
extern int alias __attribute__((alias("object")));
const long table[3] = { 1, 2, 3 };
extern __typeof(table) table_alias __attribute__((alias("table")));
