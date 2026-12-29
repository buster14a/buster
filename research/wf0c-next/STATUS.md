# Wavefront 0C after #6826: state of the work

For whoever continues this. It is removed from the branch before the pull request; the lasting parts go to buster-performance.

## Fixed points

- **A** is `main` without #6826: `46d2a75afa9e34e0e8cd4d44b35216cb227f7e3c`. **B** is #6826's head: `18aed4fda1a9c8a38e25826ccd18fd2752c1185a`.
  Another session merges `main` into #6826's branch (`claude/relaxed-einstein-ylnb4l-4961`). Don't push there; take its new head when it lands.
- This branch starts at B. Goal: 1.5x over A on 8 of 11 rows, 3 of the 5 single files among them, and 1.25x on every other row.
- Rows: ctest220, lua33, musl1336, sqlite3, shell, raddbg, radbin, lnk (one process each), and ctest220:1, lua33:1, musl1336:1 (one process a file).

## Other sessions' work to watch

| branch | what | last looked at | verdict |
|---|---|---|---|
| `codex/6506-typed-tables` (#6506, Astra; David pointed to it on 29 December) | static data tables and enumerators read in columns | `296a7dc3`, its base `1c0dde19` | objects of all 8 corpora equal its base's. Instructions, modelled cycles: raddbg 0.939, 0.967; radbin 0.984, 0.994; lnk 0.994, 1.002; sqlite3 0.999, 1.001. Don't build another reader of static tables. Take it in when it settles: worth about 3% on raddbg alone. It changes the flat-structure code that #6826 changes too. |

## Workers

None yet.
