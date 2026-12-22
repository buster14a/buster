// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Where a '#' starts a directive (#5912): only as the first token of its logical line, with splices and comments before
// it as white space (C17 5.1.1.2, 6.10p2). Any other '#', '##', '%:' or '%:%:' is a punctuator, which a macro's argument
// may spell or drop. hash_line_main.c prints each object. The values suite also builds this file with CR LF line ends and at
// every tile target, so that a '#' falls on each side of a tile's edge; hl_pad's rows move it over a 64-byte block's.
#define T(x) #x
#define X(x) T(x)
#define V(...) #__VA_ARGS__
#define D(x) 1
#define I(x) x
#define EMPTY

// Directives: nothing but white space, comments and splices before the '#' on its logical line.
/* c */ #define HL_COMMENT 1
/* a comment
   of two lines */ #define HL_COMMENT_LINES 2
/* '"# */ /**/	#define HL_COMMENTS 3
\
#define HL_SPLICE 4
  \
  \
  /* c */ \
  # /* c */ \
  define HL_SPLICES 5
	 # define HL_BLANKS 6
%: define HL_DIGRAPH 7
/* c */ %:define HL_DIGRAPH_COMMENT 8
int hl_after = 1; /* the comment ends on
  the next line */
#define HL_AFTER_COMMENT 9
int hl_after_line = 2; // a comment, spliced \
#define HL_HIDDEN 1
#define HL_AFTER_LINE 10
const int hl_directives[] = {
    HL_COMMENT, HL_COMMENT_LINES, HL_COMMENTS, HL_SPLICE, HL_SPLICES, HL_BLANKS, HL_DIGRAPH, HL_DIGRAPH_COMMENT, HL_AFTER_COMMENT, HL_AFTER_LINE,
#ifdef HL_HIDDEN
    1,
#endif
#if 1
    11,
/* c */ #else
    12,
\
%:endif
};

// Arguments: the '#' is spelled as it is written.
const char* const hl_spelled[] = {
    T(#), T(##), T(%:), T(%:%:), T(###), T(# #), T(#x), T(x#), T(x#y), T(a ## b), T(a##b),
    T((mov r0, #1)), T(#define Q 1), T(#if 0), T(%:include "x.h"), T("#" '#' #),
    X(#), X(I(#)), X(I(a # b)), V(#, ##, %:), V(#1, #2), T(/* c */ # /* c */), T({ %: 1), T(x % y),
    T(x \
      # y),
    T((x /* c
      */ # y)),
};
const int hl_dropped[] = {
    D(#), D(##), D(%:), D(I(#)), D((#, #)), I(D)(#), D(# define Q 2), D(a # b) + D(%:%:),
#ifdef Q
    1,
#endif
};
#if D(#) && D(##) && D(%:)
const int hl_if = 1;
#endif

// A header and the return from it: the last place checked lies in the other file, or further on in the same one.
#define HL_PASTE(a, b) a##b
#define HL_JOIN(a, b) HL_PASTE(a, b)
#define hl_header_(n) HL_JOIN(hl_header, n)
/* c */ #define HL_COUNT 1
/* c */ #include "hash_line.h"
/* a comment longer than the header, so that no place in one file is as far on in the other: # # # # # # # # # # # # #
   # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # #
   # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # # */ #undef HL_COUNT
/* c */ #define HL_COUNT 2
/* c */ %:include "hash_line.h"
int hl_returned = HL_HEADER; /* c
  */
/* c */ #undef HL_COUNT
\
/* c */ #define HL_COUNT 3
#include "hash_line.h"
/* c */ #define HL_RETURNED 23
int hl_returned_twice = HL_RETURNED;
#define hl_again_(n) HL_JOIN(hl_again, n)
#undef HL_COUNT
#define HL_COUNT 1
#include "hash_line_again.h"
#define HL_COUNT 2
#include "hash_line_again.h"

// Object-like macros: a '#' of the body is an ordinary token until it reaches the code.
#define HASH #
#define HASHES # ## #
#define HASH_CALL D(HASH)
const char* const hl_body[] = { X(HASH), X(HASH x), X(HASHES), X(x HASHES y), X(I(HASH)EMPTY) };
const int hl_body_dropped[] = { D(HASH), D(HASHES), HASH_CALL };

int hl_function(int x)
{
#define HL_IN_FUNCTION 13
    return x + D(# define HL_IN_FUNCTION 14) + HL_IN_FUNCTION; /* c */
#undef HL_IN_FUNCTION
}

const char* const hl_pad[] = {
    T(x#),
    T(x #),
    T(x  #),
    T(x   #),
    T(x    #),
    T(x     #),
    T(x      #),
    T(x       #),
    T(x        #),
    T(x         #),
    T(x          #),
    T(x           #),
    T(x            #),
    T(x             #),
    T(x              #),
    T(x               #),
    T(x                #),
    T(x                 #),
    T(x                  #),
    T(x                   #),
    T(x                    #),
    T(x                     #),
    T(x                      #),
    T(x                       #),
    T(x                        #),
    T(x                         #),
    T(x                          #),
    T(x                           #),
    T(x                            #),
    T(x                             #),
    T(x                              #),
    T(x                               #),
    T(x                                #),
    T(x                                 #),
    T(x                                  #),
    T(x                                   #),
    T(x                                    #),
    T(x                                     #),
    T(x                                      #),
    T(x                                       #),
    T(x                                        #),
    T(x                                         #),
    T(x                                          #),
    T(x                                           #),
    T(x                                            #),
    T(x                                             #),
    T(x                                              #),
    T(x                                               #),
    T(x                                                #),
    T(x                                                 #),
    T(x                                                  #),
    T(x                                                   #),
    T(x                                                    #),
    T(x                                                     #),
    T(x                                                      #),
    T(x                                                       #),
    T(x                                                        #),
    T(x                                                         #),
    T(x                                                          #),
    T(x                                                           #),
    T(x                                                            #),
    T(x                                                             #),
    T(x                                                              #),
    T(x                                                               #),
    T(x                                                                #),
    T(x                                                                 #),
    T(x                                                                  #),
    T(x                                                                   #),
    T(x                                                                    #),
    T(x                                                                     #),
};
