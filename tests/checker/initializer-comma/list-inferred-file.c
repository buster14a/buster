#pragma clang diagnostic warning "-Wself-assign"

int values[] = { [8] = missing_element, 2 };

int size(void)
{
    int number = 0;
    number = number;
    return sizeof(values) + number;
}
