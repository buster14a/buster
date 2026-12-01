int target(int);

int call_statement(int x)
{
    [[clang::nomerge]] target(x);
    return x;
}

int call_return(int x)
{
    [[clang::nomerge]] return target(x);
}

int call_branch(int x)
{
    [[clang::nomerge]] if (x) target(x);
    return x;
}
