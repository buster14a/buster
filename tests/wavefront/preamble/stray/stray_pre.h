#ifndef STRAY_PRE_H
#define STRAY_PRE_H
#define STRAY_DROP(x)
#define STRAY_BODY STRAY_DROP(@)
#pragma pack(push, 1)
struct StrayPack { char c; int x; };
#pragma pack(pop)
extern int stray_pre_probe STRAY_BODY;
#endif
