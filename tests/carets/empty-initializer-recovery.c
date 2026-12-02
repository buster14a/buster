int declaration_bindings(void) {
  int value = , sibling = 1;
  int trailing = 2, pointer_target = ;
  int *use_ordinary_types = &pointer_target;
  __auto_type unavailable_type = ;
  return value + sibling + trailing + *use_ordinary_types + unavailable_type;
}

int array_binding(void) {
  int values[] = ;
  return sizeof(values);
}

struct Forward;
int incomplete_binding(void) {
  struct Forward value = ;
  return sizeof(value);
}

int loop_binding(void) {
  for (int value = ; ; )
    return value;
}

int warning_scope(void) {
  int unused_in_invalid_scope = ;
  {
    int unused_in_inner_scope;
  }
  return 0;
}

int valid_control(void) {
  int values[] = {1, 2}, sibling = 3;
  __auto_type pointer = &values[1];
  int unused_in_valid_scope;
  return *pointer + sibling;
}

int independent_error(void) {
  return unavailable;
}

int inferred_redeclaration(void) {
  int first;
  __auto_type first = ;
#if __STDC_VERSION__ >= 202311L
  int *second;
  auto *second = ;
  (void)**second;
#endif
  return *first;
}
