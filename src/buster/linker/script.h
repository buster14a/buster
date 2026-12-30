// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// A linker script's parse tree.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>

typedef struct LinkerScriptExpr LinkerScriptExpr;
struct LinkerScriptExpr
{
    uint8_t kind;
    // A binary operator's token (TOK_* below) for BINARY, its operand's for UNARY.
    uint32_t op;
    uint64_t number;
    // A symbol's name, a call's function name or (ADDR/SIZEOF/LOADADDR) the section named.
    String8 name;
    // An ASSERT call's message.
    String8 text;
    LinkerScriptExpr* a;
    LinkerScriptExpr* b;
    LinkerScriptExpr* c;
};

#define BUSTER_LINKER_SCRIPT_EXPR_NUMBER 1
#define BUSTER_LINKER_SCRIPT_EXPR_SYMBOL 2
#define BUSTER_LINKER_SCRIPT_EXPR_DOT 3
#define BUSTER_LINKER_SCRIPT_EXPR_UNARY 4
#define BUSTER_LINKER_SCRIPT_EXPR_BINARY 5
#define BUSTER_LINKER_SCRIPT_EXPR_TERNARY 6
#define BUSTER_LINKER_SCRIPT_EXPR_CALL 7
// SIZEOF_HEADERS (#5053): the size of the ELF header and program headers.
#define BUSTER_LINKER_SCRIPT_EXPR_HEADERS 8

typedef struct LinkerScriptPattern LinkerScriptPattern;
struct LinkerScriptPattern
{
    String8 text;
    // 0 none, 1 SORT, 2 SORT_BY_NAME, 3 SORT_BY_ALIGNMENT.
    uint32_t sort;
};

typedef struct LinkerScriptContent LinkerScriptContent;
struct LinkerScriptContent
{
    uint8_t kind;
    // An assignment's target ('.' for the location counter).
    String8 name;
    bool plus;
    bool hidden;
    bool conditional;
    LinkerScriptExpr* expr;
    // An ASSERT statement's message.
    String8 text;
    // A BYTE/SHORT/LONG/QUAD statement's width in bytes.
    uint32_t data_size;
    LinkerScriptPattern* patterns;
    uint32_t pattern_count;
    uint32_t pattern_capacity;
    bool keep;
    // An input description's file pattern (#5848), or empty for `*`, every file: INSERT scripts' alone, which the
    // scripted layout refuses (linker_script_names_files).
    String8 file;
};

#define BUSTER_LINKER_SCRIPT_CONTENT_ASSIGN 1
#define BUSTER_LINKER_SCRIPT_CONTENT_INPUT 2
#define BUSTER_LINKER_SCRIPT_CONTENT_DATA 3
#define BUSTER_LINKER_SCRIPT_CONTENT_FILL 4
#define BUSTER_LINKER_SCRIPT_CONTENT_ASSERT 5
#define BUSTER_LINKER_SCRIPT_CONTENT_CONSTRUCTORS 6
#define BUSTER_LINKER_SCRIPT_CONTENT_PROVIDE 7

typedef struct LinkerScriptSection LinkerScriptSection;
struct LinkerScriptSection
{
    String8 name;
    // The address expression before ':' (0 included), or null for the location counter's.
    LinkerScriptExpr* address;
    bool info;
    bool noload;
    LinkerScriptExpr* at;
    // A leading ALIGN(n) command's expression (the section's alignment), or null.
    LinkerScriptExpr* align;
    LinkerScriptContent* contents;
    uint32_t content_count;
    uint32_t content_capacity;
    String8* phdrs;
    uint32_t phdr_count;
    uint32_t phdr_capacity;
    // The = fill expression after the phdr tags, or null.
    LinkerScriptExpr* fill;
};

typedef struct LinkerScriptStmt LinkerScriptStmt;
struct LinkerScriptStmt
{
    uint8_t kind;
    // A section command's section (SECTION only).
    LinkerScriptSection section;
    // An assignment's target ('.' for the location counter).
    String8 name;
    bool plus;
    bool hidden;
    bool conditional;
    LinkerScriptExpr* expr;
    // An ASSERT statement's message.
    String8 text;
};

#define BUSTER_LINKER_SCRIPT_STMT_SECTION 1
#define BUSTER_LINKER_SCRIPT_STMT_ASSIGN 2
#define BUSTER_LINKER_SCRIPT_STMT_ASSERT 3
#define BUSTER_LINKER_SCRIPT_STMT_PROVIDE 4

typedef struct LinkerScriptItem LinkerScriptItem;
struct LinkerScriptItem
{
    uint8_t kind;
    // An INSERTED item's target section (name), with `after` for INSERT AFTER (else BEFORE).
    String8 name;
    bool plus;
    bool hidden;
    bool conditional;
    bool after;
    LinkerScriptExpr* expr;
    String8 text;
    // A SECTIONS block's statements in order.
    LinkerScriptStmt* stmts;
    uint32_t stmt_count;
    uint32_t stmt_capacity;
};

#define BUSTER_LINKER_SCRIPT_ITEM_ASSIGN 1
#define BUSTER_LINKER_SCRIPT_ITEM_PROVIDE 2
#define BUSTER_LINKER_SCRIPT_ITEM_ASSERT 3
#define BUSTER_LINKER_SCRIPT_ITEM_SECTIONS 4
// A SECTIONS block with an INSERT AFTER/BEFORE suffix (#5033, a -dT default script's form): its statements
// are the inserted sections, `name` the target section and `after` the direction.
#define BUSTER_LINKER_SCRIPT_ITEM_INSERTED 5

typedef struct LinkerScriptPhdr LinkerScriptPhdr;
struct LinkerScriptPhdr
{
    String8 name;
    uint32_t type;
    uint32_t flags;
    bool has_flags;
    bool filehdr;
    bool phdrs;
};

typedef struct LinkerScriptVersionNode LinkerScriptVersionNode;
struct LinkerScriptVersionNode
{
    String8 name;
    String8 parent;
    String8* globals;
    uint32_t global_count;
    uint32_t global_capacity;
    String8* locals;
    uint32_t local_count;
    uint32_t local_capacity;
};

typedef struct LinkerScript LinkerScript;
struct LinkerScript
{
    String8 entry;
    // OUTPUT_FORMAT's class: "elf32-i386" (the kernel's setup and realmode scripts) against the default 64-bit.
    bool elf32;
    LinkerScriptPhdr* phdrs;
    uint32_t phdr_count;
    uint32_t phdr_capacity;
    // A VERSION command's nodes, as a --version-script file's definitions are.
    LinkerScriptVersionNode* version_nodes;
    uint32_t version_count;
    uint32_t version_capacity;
    LinkerScriptItem* items;
    uint32_t item_count;
    uint32_t item_capacity;
    // Every name a plain assignment defines, in parse order (duplicates included): what a conversion must not
    // leave to its object definition.
    String8* defined;
    uint32_t defined_count;
    uint32_t defined_capacity;
    // Every name a PROVIDE offers, in parse order: defined by the script only where nothing else defines it.
    String8* provided;
    uint32_t provided_count;
    uint32_t provided_capacity;
    // Every name a HIDDEN or PROVIDE_HIDDEN assignment hides, in parse order (#5053).
    String8* hidden;
    uint32_t hidden_count;
    uint32_t hidden_capacity;
};

#define BUSTER_LINKER_SCRIPT_TOKEN_LE 514
#define BUSTER_LINKER_SCRIPT_TOKEN_GE 515
#define BUSTER_LINKER_SCRIPT_TOKEN_EQ 516
#define BUSTER_LINKER_SCRIPT_TOKEN_NE 517
#define BUSTER_LINKER_SCRIPT_TOKEN_LAND 518
#define BUSTER_LINKER_SCRIPT_TOKEN_LOR 519

bool linker_script_ident_start(char c);

bool linker_script_ident_part(char c);

bool linker_script_name_is(String8 name, const char* text);

LinkerScript* linker_script_parse(String8 content, Arena* arena, uint64_t* error_offset);

bool linker_script_glob(String8 pattern, String8 text);

bool linker_script_names_files(const LinkerScript* script);

bool linker_script_matches_name(const LinkerScript* script, String8 name);

bool linker_script_defines(const LinkerScript* script, String8 name);

bool linker_script_provides(const LinkerScript* script, String8 name);

bool linker_script_apply(uint32_t op, uint64_t left, uint64_t right, uint64_t* out);
