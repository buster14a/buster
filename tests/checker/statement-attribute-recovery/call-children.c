int target(int);
int pair(int, int);
int work(void);

int earlier_argument(void)
{
    [[clang::nomerge]] return pair(work(), missing);
}

int later_argument(void)
{
    [[clang::nomerge]] return pair(missing, work());
}

int failed_argument(void)
{
    [[clang::nomerge]] return target(work() + missing);
}

int recovered_argument(void)
{
    [[clang::nomerge]] return target(target(missing));
}

int recovered_and_valid_arguments(void)
{
    [[clang::nomerge]] return pair(target(missing), work());
}

int failed_statement_expression(void)
{
    [[clang::nomerge]] return target(({ work(); missing; }));
}
