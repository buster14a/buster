#define MY_LINE() __LINE__
int p_line_sink(int line);
int p_unit_mid(void)
{
    return p_line_sink(MY_LINE()) + p_line_sink(MY_LINE());
}
