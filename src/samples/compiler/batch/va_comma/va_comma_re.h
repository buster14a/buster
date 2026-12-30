// Unguarded header re-included across units in a batch (#6980).
#undef B_RE_LOG
#define B_RE_LOG(a, ...) b_sink((a) + B_RE_K, ## __VA_ARGS__, -999)
