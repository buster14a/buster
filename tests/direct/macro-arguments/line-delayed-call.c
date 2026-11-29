#define LOCATION() __LINE__
#define CALL(f) f()
int value = CALL(LOCATION
);
