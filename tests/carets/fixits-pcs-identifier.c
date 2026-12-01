#define ARGUMENT convention_name
#define INSIDE_ATTRIBUTE __attribute__((pcs(convention_name)))
#define FORWARD_ARGUMENT(name) __attribute__((pcs(name)))

void definition(void) __attribute__((pcs(k))) {}
void direct(void) __attribute__((pcs(convention_name)));
void known_identifier(void) __attribute__((pcs(aapcs)));
void complete_invocation(void) __attribute__((pcs(ARGUMENT)));
void interior(void) INSIDE_ATTRIBUTE;
void forwarded(void) FORWARD_ARGUMENT(convention_name);
void valid_spelling(void) __attribute__((pcs("aapcs")));
void other_convention(void) __attribute__((regparm(1)));
