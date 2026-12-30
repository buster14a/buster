// Batch header replay and template-cache coverage for GNU `, ## __VA_ARGS__` (#6980).
#ifndef VA_COMMA_BATCH_H
#define VA_COMMA_BATCH_H
#ifndef B_TAG
#define B_TAG 10
#endif
extern int b_sink(int tag, ...);
#define B_S1(...) #__VA_ARGS__
#define B_S(...) B_S1(__VA_ARGS__)
#define B_F(a, ...) B_F(a, 1, ## __VA_ARGS__)
#define B_GN(a, args...) [a, ## args]
#define B_LOG(tag, ...) b_sink((tag) + B_TAG, ## __VA_ARGS__, -999)
#define B_LOGN(tag, args...) b_sink((tag) + B_TAG, ## args, -999)
#endif
