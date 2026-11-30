#pragma clang diagnostic warning "-Wself-assign"

extern int values[4];
int values[] = { missing_element, 2 };

int size(void)
{
    int number = 0;
    number = number;
    return sizeof(values) + number;
}
