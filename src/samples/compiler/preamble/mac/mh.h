#ifndef MH_GUARD_H
#define MH_GUARD_H
#define MH_S 5
#define MH_MED_MACRO_16 7
#define MH_LONG_MACRO_OVER_TWENTY_FOUR_BYTES 9
#define MH_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST 13
#define MH_VFS_HEX 0x1fu
#define MH_VFS_CHR 'A'
#define MH_VFS_STR "mh_vfs_5270"
#define MH_VFS_LEAF(x) (((x) + (int)MH_VFS_HEX + (int)MH_VFS_CHR) + (int)(unsigned char)(MH_VFS_STR[0]))
#define MH_VFS_WRAP(x) (MH_VFS_LEAF((x) + 1) + MH_VFS_LEAF((x) + 2))
#define MH_TMP 99
#undef MH_TMP
#endif
