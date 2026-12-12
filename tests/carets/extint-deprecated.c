_ExtInt(32) file_var;
unsigned _ExtInt(16) unsigned_var;
_ExtInt(32) multi_a, multi_b, *multi_p;
typedef _ExtInt(24) Int24;
Int24 alias_var;
typedef _ExtInt(32) (*Callback)(_ExtInt(16));
struct Holder {
    _ExtInt(12) member;
    unsigned _ExtInt(9) bits : 9;
};
_ExtInt(32) convert(_ExtInt(8) argument)
{
    return (_ExtInt(32))argument;
}
#define EXTINT_ALIAS _ExtInt(32)
EXTINT_ALIAS macro_var;
int main(void)
{
    _ExtInt(32) local = 0;
    (void)(_ExtInt(16))0;
    (void)sizeof(_ExtInt(32));
    (void)sizeof(typeof(_ExtInt(32)));
    (void)sizeof(typeof(local));
    (void)(_Generic((_ExtInt(32))0, _ExtInt(32) : 1, default : 0));
    (void)(_ExtInt(32)){
        5
    };
    (void)_Alignof(_ExtInt(16));
    return (int)(file_var + unsigned_var + local + convert(1));
}
