struct Record { int field; };
int target(int);
int *pointer(int);

int selected_generic(int x)
{
    [[clang::nomerge]] return _Generic(x, int: target((struct Record)x),
                                      default: ({ [[clang::nomerge]] target(1); }));
}

int discarded_generic(int x, int *p)
{
    [[clang::nomerge]] return _Generic(x, int: pointer((struct Record)x)[p],
                                      default: ({ [[clang::nomerge]] target(1); }));
}

int selected_choice(int x)
{
    [[clang::nomerge]] return __builtin_choose_expr(1, target((struct Record)x),
                                                   ({ [[clang::nomerge]] target(1); }));
}

int unevaluated_call(int x)
{
    [[clang::nomerge]] return target((struct Record)x) + sizeof(({ [[clang::nomerge]] target(1); }));
}

int evaluated_call(int x)
{
    [[clang::nomerge]] return target((struct Record)x) + ({ [[clang::nomerge]] target(1); });
}
