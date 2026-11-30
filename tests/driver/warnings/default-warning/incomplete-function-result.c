struct Record;
typedef struct Record Result;
struct Record;

Result declared_only(void);
Result *complete_pointer(void) { return 0; }
#ifdef INCOMPLETE_PARAMETER
Result incomplete(struct Record parameter) {}
#else
Result incomplete(void) {}
#endif
