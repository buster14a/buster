// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define DECLARATION_ATTRIBUTES __attribute__((unused))

int declared_function(int);
int second_function(int);

void correct_name(void)
{
    DECLARATION_ATTRIBUTES declared_funtion(1 + unread_argument);
    DECLARATION_ATTRIBUTES declared_funtion(int parameter, ... , 1);
    after_typo = 0;
}

void keep_declaration(void)
{
    DECLARATION_ATTRIBUTES nonexistent_function(int parameter, 1);
    (void)nonexistent_function;
    DECLARATION_ATTRIBUTES missing_bound_decl(int values[missing_bound unread_tail]);
    after_declaration = 0;
}

void keep_attribute_error(void)
{
    [[maybe_unused]] __attribute__((aligned(missing_alignment))) second_funtion(,);
    after_attribute = 0;
}

void recover_empty_parameters(void)
{
    DECLARATION_ATTRIBUTES missing_parameter_list(int parameter, ,);
    after_parameters = 0;
}
