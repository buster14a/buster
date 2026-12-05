int retired(void) __attribute__((unavailable("use replacement")));
extern int retired_object __attribute__((unavailable("use another object")));
#define RETIRED_CALL() retired()

#ifdef UNAVAILABLE_CONTEXT
__attribute__((unavailable))
#endif
int earlier(void) { return RETIRED_CALL(); }

#ifdef UNAVAILABLE_CONTEXT
__attribute__((unavailable))
#endif
int earlier_object(void) { return retired_object; }

#ifdef INDEPENDENT_ERROR
int independent(void) { return unknown; }
#endif

#ifndef VALID_PARSE
int broken = ;
#endif
