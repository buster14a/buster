// #4634: CheckMain's -Wmain warnings on a redefined main precede its redefinition error, in each form.
#if defined(KR_FORM)
int main(a) int a; { return a; }
int main(a) int a; { return a; }
#elif defined(RETURN_FORM)
long main(void) { return 0; }
long main(void) { return 0; }
#elif defined(STATIC_FORM)
static int main(void) { return 0; }
static int main(void) { return 0; }
#elif defined(VARIADIC_FORM)
int main(int argc, char** argv, ...) { return argc; }
int main(int argc, char** argv, ...) { return argc; }
#else
int main(int a) { return a; }
int main(int a) { return a; }
#endif
