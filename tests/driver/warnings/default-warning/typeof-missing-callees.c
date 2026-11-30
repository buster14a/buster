int declared(int);

typeof(k()) global;
__typeof__(declared(inner_missing())) nested;
__typeof__((parenthesized)()) grouped;
typeof(missing_object) bad_object;
typeof(lookup() + second_lookup()) siblings;
#if __STDC_VERSION__ >= 202311L
typeof_unqual(missing_unqualified()) unqualified;
#endif

int use(void)
{
    typeof(local_missing()) local;
    return local + global + subsequent_fault;
}
