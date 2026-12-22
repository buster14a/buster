// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// String literals a line leaves open where clang accepts them (#5894): skipped groups, comments, #pragma lines, macro
// bodies that are never expanded or whose text is discarded, and macro arguments that are discarded or stringized. An
// open string takes the rest of its line, a ')' or a comment opener included. Strings continued with a splice, blanks
// between its backslash and its newline included, are not open. The values suite refuses the open strings that survive;
// open_string_main.c prints each value.
#define OS_UNUSED "open
#define OS_UNUSED_WIDE L"open /* no comment
#define OS_UNUSED_FN(x) x "open )
#define OS_DROP(x)
#define OS_SECOND(x, y) y
#define OS_ID(x) x
#define OS_VA(...)
#define OS_STR(x) #x
#define OS_VSTR(...) #__VA_ARGS__
#define OS_XSTR(x) OS_STR(x)
#define OS_BODY "body \t end
#define OS_BODY_WIDE L"wide
#define OS_BODY_QUOTE "quote\"
#define OS_PASTE(a, b) OS_DROP(a##b)
#pragma open_string "open

#if 0
"open
#elif 1
int os_live = 1;
#else
don't "open
#endif
// "open
/* "open
*/
OS_DROP("open
)
OS_DROP("open) /* "
)
OS_DROP(L"open
)
OS_DROP(u8"open
)
OS_DROP(OS_BODY)
OS_DROP(OS_BODY_WIDE)
OS_DROP((1, ["open
]))
OS_DROP("spl\
iced
)
OS_ID(OS_DROP)("open
)
OS_VA(1, "open
, "closed", "open
)
OS_PASTE("open
,)
int os_second = OS_SECOND("open, 1
, 2);
int os_body_second = OS_SECOND(OS_BODY, 3);

const char os_str[] = OS_STR("open
);
const char os_str_escape[] = OS_STR("a\tb\\ c
);
const char os_str_wide[] = OS_STR(1 L"open
 2);
const char os_str_splice[] = OS_STR(x "ab\
cd
+ "z");
const char os_str_body[] = OS_XSTR(1 OS_BODY 2);
const char os_str_wide_body[] = OS_XSTR(OS_BODY_WIDE);
const char os_str_quote[] = OS_XSTR(OS_BODY_QUOTE);

const char os_splice[] = "ab\
cd";
const char os_splice_blank[] = "ab\  	
cd";
const char os_splice_blank_escape[] = "a\\ 
nb";
const int os_splice_blank_wide[] = L"ab\ 
cd";
const char os_str_blank_variadic[] = OS_VSTR("ab\ 
cd",L"a\\ 	
nb"+1);
const char os_str_blank_space[] = OS_VSTR(x"ab\ 
cd" ,y);
#define OS_SPLICE_BLANK "ab\ 
cd"
const char os_splice_blank_body[] = OS_SPLICE_BLANK;
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
OS_DROP(xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx "abc
)
int os_after_edges = 4;
