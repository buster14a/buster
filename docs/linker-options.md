# Linker options in the C driver

The C command treats `-Wl,a,b,...` as comma-separated linker arguments and
`-Xlinker ARG` as one literal linker argument. They are not warning options.
Bare `-Wl` and `-Wl=...` are malformed transports and are diagnosed, never
treated as warning flags. Forwarded arguments and native `-l` / `-L` arguments
retain their relative order. Another driver's option still owns its operand: for example,
`-o -Wl,result` names an output file rather than forwarding an option.

```sh
build/compiler main.c -L ./lib -lwidget '-Wl,-rpath,$ORIGIN/lib' -o app
build/compiler main.c -Xlinker -rpath -Xlinker '/a,path/with,commas' -o app
```

The shell quotes above preserve `$ORIGIN` and commas. Buster does not expand
runtime paths; the loader interprets them. `-L` selects libraries at link time,
whereas `-rpath` records directories to search when the executable runs.

The C driver forwards these options only through `-Wl,` or `-Xlinker`, with
one exception: `-rpath DIRECTORY`, two arguments, which clang and GCC take
as a driver option and SQLite's Makefile passes (#1854), is forwarded as
`-Xlinker -rpath -Xlinker DIRECTORY` is, its operand literal (a comma is part of
the directory). For example, use `-Wl,--rpath=` for an explicitly empty path;
bare `-rpath=` is an unsupported driver option, as it is for clang. Compiler options such as `-Rpass=inline`
do not enter the linker stream and cannot accidentally become runtime paths.
If explicitly forwarded as `-Wl,-Rpass=inline`, however, the argument has the
linker's joined `-RPATH` meaning, with the literal path `pass=inline`.

## Supported direct-link options

| Linker arguments | Effect |
| --- | --- |
| `-rpath PATH`, `--rpath PATH`, `-rpath=PATH`, `--rpath=PATH`, `-R PATH`, `-RPATH` | Append a runtime search path. Repeated paths are joined with `:` in command-line order; empty components are retained. `-R` follows lld's alias for `--rpath`; an existing non-directory argument is GNU ld's `--just-symbols` form and is refused. |
| `-rpath-link DIRS`, `--rpath-link DIRS`, `-rpath-link=DIRS`, `--rpath-link=DIRS` | Append directories searched first for a DT_NEEDED name in the library check's offline search, as GNU ld searches them; nothing is recorded in the output. Repeated paths are joined with `:`; empty components are the working directory. |
| `--enable-new-dtags`, `--disable-new-dtags` | Select `DT_RUNPATH` (the default) or `DT_RPATH`; the last selection wins. |
| `-e NAME`, `--entry NAME`, `--entry=NAME` | Select a defined, non-local code symbol as the entry point. The last selection wins. An undefined entry is an error, not a fallback to `_start`. |
| `--as-needed`, `--no-as-needed` | Select whether subsequent named libraries need a reference to be retained. The default preserves the driver's existing as-needed behavior. A repeated library explicitly retained by any no-as-needed occurrence is kept once. |
| `-l LIB`, `-lLIB`, `-L DIR`, `-LDIR` | The same library and search-directory requests as native driver options. |
| `-z now` (also joined, for example `-znow`) | Emit `DT_BIND_NOW` with `DF_BIND_NOW` and, in a PIE, `DF_1_NOW`, as GNU ld does. The writer binds eagerly in any case (no lazy PLT). |
| `-z relro`, `-z noexecstack`, `-z text` (also joined) | Request existing writer policies: RELRO, a non-executable stack, and no relocations into read-only memory. |
| `-z max-page-size=SIZE` | Set the maximum page size (plain, `0x` or K/M/G-scaled). A scripted layout uses it as its PT_LOAD alignment; the fixed layout's own alignment stands. |
| `--build-id=sha1`, `--build-id=md5`, `--build-id=uuid`, `--build-id=0xHEX` | A build-id note is emitted either way, as for `--build-id` above. `--build-id=none` is refused rather than silently emitting one. |
| `--fatal-warnings`, `--no-warn-rwx-segments`, `--discard-none` | Taken with no effect: the writer prints none of the warnings they govern and discards no section `--discard-none` would keep. |
| `--orphan-handling=warn`, `--orphan-handling=place`, `--orphan-handling=error` | Recorded for a scripted layout's orphan sections: placed (at `warn`/`place`, without the warning), or refused at `error`. The fixed layout places every section by class. |
| `--build-id`, `--eh-frame-hdr`, `--hash-style=gnu` | Request metadata already emitted by the writer. Other build-ID or hash-style modes are not implied. |

GNU ld gives `-R FILE` the `--just-symbols` meaning and only treats a directory
as `--rpath`; lld treats `-R` as an alias for `--rpath`. Buster accepts `-R` for
a path that is absent or a directory, and refuses an existing non-directory so
that the GNU form is never silently reinterpreted. Use `-rpath` when the
runtime search path contains a file-like name. Static executables and static
PIEs have no dynamic loader, so they refuse runtime paths.

Entry selection does not omit the normal C runtime startup inputs or convert
a C function into a process-entry ABI. A custom entry must implement that ABI.

Unknown options and unimplemented behaviors are errors naming the requested
option. In particular, the direct C path does not implement `--defsym`, `-Map`,
version scripts, SONAME selection, whole-archive, or section garbage collection.
These requests are no longer silently dropped. Invalid commands do not create
an output or replace an existing destination. This is an explicit supported
subset, not arbitrary passthrough to a system linker.

Commands that do not link (`-c`, `-fsyntax-only`, `-E`, and checker-only modes)
consume linker forwarding and leave its payload unused. A missing operand to
`-Xlinker` or `-rpath` remains a malformed driver command. Forwarded operands such as `-E`,
`-c`, `--version`, or a filename do not become driver actions or source inputs.

### Empty runtime paths (#1534)

An explicitly empty path is intentional compatibility behavior, distinct from
an option with no argument. `-Wl,-rpath,` and `-Xlinker -rpath -Xlinker ''`
emit an empty `DT_RUNPATH`; `-Wl,-rpath` is a missing-argument error. Repeated
options preserve empty components too: `-Wl,-rpath,,-rpath,/after` records
`:/after`. Buster does not silently remove or reject these requested bytes.

The loader interprets the result. In glibc, a wholly empty `DT_RUNPATH` or
`DT_RPATH` is ignored, whereas an empty component in a nonempty colon-separated
path searches the current working directory. These are different cases in
[`decompose_rpath` and `fillin_rpath`](https://sources.debian.org/src/glibc/2.44-1/elf/dl-load.c/).
Build recipes that do not intend a current-directory search should omit empty
components when constructing a runtime path, or omit the option altogether
when no path is wanted.

## Raw linker and writer

[`link-foreign`](foreign-driver.md) accepts raw linker arguments without the
`-Wl` / `-Xlinker` transport. It shares entry, runtime-path, dtags and fixed-output
policy parsing with the C driver; its existing additional input/output options
remain available. Runtime paths apply to dynamic PIE and shared-library output.
The raw linker refuses them for static executables and static PIE, which have
no dynamic loader to interpret the path.

`ExecutableDynamic.runpath` is a borrowed bounded slice retained until writing
finishes. A null pointer with zero length means no tag; a non-null pointer with
zero length requests an explicit empty path. Embedded NUL bytes, null pointers
with nonzero lengths, and overflowing ELF string sizes are refused before
publication. `old_dtags` selects the tag without changing the path bytes.

## Regression coverage

`test-checker-driver --executable ./build/compiler` covers both forwarding
forms, mixed and repeated options, actual ELF tags, scalar/vector byte identity,
entry execution, loading a temporary DSO through `$ORIGIN`, ordered library
retention, compile-only consumption, and named failures with unchanged output.
The raw foreign-driver suite inspects both `DT_RUNPATH` and `DT_RPATH`.
