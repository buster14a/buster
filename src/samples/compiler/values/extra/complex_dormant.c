#define DORMANT_IMAGINARY 1i
#define DORMANT_COMPLEX _Complex int
#if 0
int _Complex skipped_complex;
double skipped_imaginary = __real__ skipped_complex;
#endif
int complex_dormant(void) { return 1; }
