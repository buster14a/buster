#pragma clang diagnostic warning "-Wself-assign"

struct Opaque;
struct Opaque earlier(void) {}

int size(void)
{
    struct Element { int value; };
    struct Element values[] = { { missing_element }, { 2 } };
    int number = 0;
    number = number;
    return sizeof(values) + number;
}
