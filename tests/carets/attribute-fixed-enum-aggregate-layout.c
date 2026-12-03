// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

enum Record : int {
    RecordBytes = sizeof(struct RecordProbe { enum Record one, two[2]; }),
    RecordReuse = sizeof(struct RecordProbe),
    RecordValue = 200
} __attribute__((mode(QI)));

enum AlignedRecord : int {
    FieldAlignment = _Alignof(union AlignmentProbe { enum AlignedRecord rows[2][3]; char character; })
} __attribute__((mode(QI)));

enum NestedRecord : int {
    NestedSize = sizeof(struct NestedProbe { union InnerProbe { enum NestedRecord field; } one; })
} __attribute__((mode(QI)));

enum PointerField : int {
    PointerBytes = sizeof(struct { enum PointerField *pointer; })
} __attribute__((mode(QI)));

enum UnevaluatedRecord : int {
    UnevaluatedSize = sizeof(sizeof(struct { enum UnevaluatedRecord field; }))
} __attribute__((mode(QI)));

enum RecordPointer : int {
    RecordPointerSize = sizeof(struct { enum RecordPointer field; } *)
} __attribute__((mode(QI)));

enum ArrayPointer : int {
    ArrayPointerSize = sizeof(enum ArrayPointer (*)[2])
} __attribute__((mode(QI)));

enum Atomic : int {
    AtomicSize = sizeof(_Atomic(enum Atomic))
} __attribute__((mode(QI)));

enum UnevaluatedAtomic : int {
    UnevaluatedAtomicSize = sizeof(sizeof(_Atomic(enum UnevaluatedAtomic)))
} __attribute__((mode(QI)));

enum Forward : int;
typedef struct { enum Forward field; } BeforeDefinition;
enum Forward : int {
    EarlierSize = sizeof(BeforeDefinition)
} __attribute__((mode(QI)));

_Static_assert(sizeof(enum Record) == 4 && RecordBytes == 12 && RecordReuse == 12, "query the record's member layouts once");
_Static_assert(RecordValue == -56, "preserve observed size while converting enumerator values");
_Static_assert(sizeof(enum AlignedRecord) == 4 && FieldAlignment == 4, "alignment queries observe nested array elements");
_Static_assert(sizeof(enum NestedRecord) == 4 && NestedSize == 4, "queries reach by-value fields of nested records");
_Static_assert(sizeof(enum PointerField) == 1 && PointerBytes == sizeof(void *), "pointer fields use their own layout");
_Static_assert(sizeof(enum UnevaluatedRecord) == 4 && UnevaluatedSize == sizeof(unsigned long), "field formation checks layout in an unevaluated query");
_Static_assert(sizeof(enum RecordPointer) == 4 && RecordPointerSize == sizeof(void *), "record field is checked before forming its pointer");
_Static_assert(sizeof(enum ArrayPointer) == 4 && ArrayPointerSize == sizeof(void *), "array element is checked before forming its pointer");
_Static_assert(sizeof(enum Atomic) == 4 && AtomicSize == 4, "an evaluated atomic query observes the underlying enum");
_Static_assert(sizeof(enum UnevaluatedAtomic) == 1 && UnevaluatedAtomicSize == sizeof(unsigned long), "an inner atomic query stays unevaluated");
_Static_assert(sizeof(enum Forward) == 1 && EarlierSize == 4, "record field retains the earlier forward layout");

int layout(void) { return sizeof(enum Record) + sizeof(enum PointerField); }
#ifndef VALID_ONLY
int independent = absent;
#endif
