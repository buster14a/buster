#ifndef P_LINE_FS_H
#define P_LINE_FS_H
#define P_FS() __LINE__
enum
{
    P_FS_AT = P_FS()
};
int p_fs_sink(int line);
#endif
