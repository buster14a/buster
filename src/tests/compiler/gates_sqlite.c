// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// SQLite with its database in a file (#5635), which tests/compiler/gates.c's sqlite gate includes. Its other scripts run in :memory:, where
// the pager's journal, the write-ahead log and the file system's code are compiled and never run.
//   commit  a rollback journal: two transactions, then a second process reads the file
//   wal     a write-ahead log: a second process reads what was committed while the writer waits with its connection open. Then the writer
//           copies the log into the file, and a third process reads that
// Each runs in a new directory with each shell that it is given, and what is read has to be the text below, whichever compiler made
// the shell. All the readers have -readonly, so that none of them can make a database that is missing.

// How long a shell may take, in seconds.
#define BUSTER_WF_SQ_SECONDS 60u

// The writer's transactions. The page cache holds ten pages, so that pages go to the file or the log before the commit. The second
// transaction changes and deletes rows that the first one committed, whose pages the rollback journal keeps.
static const char wf_sq_write[] =
    "PRAGMA cache_size=10;\n"
    "BEGIN;\n"
    "CREATE TABLE item(id INTEGER PRIMARY KEY, k TEXT UNIQUE, v);\n"
    "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 3000)\n"
    "INSERT INTO item SELECT i, printf('k%04d', i * 7919 % 3001), CASE i % 5 WHEN 0 THEN NULL WHEN 1 THEN i * 1000003 WHEN 2 THEN i / 8.0\n"
    "WHEN 3 THEN 'text ' || i ELSE CAST(printf('%08x', i * 2654435761 & 4294967295) AS BLOB) END FROM n;\n"
    "COMMIT;\n"
    "BEGIN;\n"
    "UPDATE item SET v = 'changed ' || id WHERE id % 7 = 0;\n"
    "DELETE FROM item WHERE id % 11 = 0;\n"
    "COMMIT;\n"
    ".print committed\n";

static const char wf_sq_read[] =
    "PRAGMA journal_mode;\n"
    "SELECT sql FROM sqlite_schema WHERE type = 'table';\n"
    "SELECT typeof(v), count(*), sum(id), sum(length(v)) FROM item GROUP BY 1 ORDER BY 1;\n"
    "SELECT id, k, typeof(v), quote(v) FROM item WHERE k BETWEEN 'k1000' AND 'k1011' ORDER BY k;\n"
    "PRAGMA integrity_check;\n";

// What wf_sq_read prints after the journal's mode.
static const char wf_sq_rows[] =
    "CREATE TABLE item(id INTEGER PRIMARY KEY, k TEXT UNIQUE, v)\n"
    "blob|468|702702|3744\n"
    "integer|467|699717|4497\n"
    "null|468|702680|\n"
    "real|467|699684|2783\n"
    "text|858|1288309|8575\n"
    "1638|k1000|text|'changed 1638'\n"
    "2726|k1001|integer|2726008178\n"
    "813|k1002|text|'text 813'\n"
    "1901|k1003|integer|1901005703\n"
    "2989|k1004|text|'changed 2989'\n"
    "1076|k1005|integer|1076003228\n"
    "2164|k1006|blob|X'3663663061633334'\n"
    "251|k1007|integer|251000753\n"
    "1339|k1008|blob|X'3863323938306362'\n"
    "2427|k1009|real|303.375\n"
    "514|k1010|blob|X'6162363235353632'\n"
    "1602|k1011|real|200.25\n"
    "ok\n";

// Reads FD to the end of TEXT, or to the line LAST if there is one. False for the end of the file before that line, more text than fits, or
// no more of it before the time is up.
static bool wf_sq_receive(int fd, const char* last, char* text, size_t capacity)
{
    const double end = wf_now_sec() + (double)BUSTER_WF_SQ_SECONDS;
    size_t length = strlen(text);
    const size_t start = length;
    bool more = true;
    bool found = false;
    while (more)
    {
        struct pollfd ready = { .fd = fd, .events = POLLIN };
        const double left = end - wf_now_sec();
        const int count = left > 0.0 && length + 1u < capacity ? poll(&ready, 1u, (int)(left * 1000.0) + 1) : 0;
        const ssize_t n = count > 0 ? read(fd, text + length, capacity - length - 1u) : -1;
        if (n > 0)
        {
            length += (size_t)n;
            text[length] = '\0';
            const char* const line = last != NULL ? strstr(text + start, last) : NULL;
            found = line != NULL && (line == text || line[-1] == '\n');
        }
        else if (n == 0)
        {
            found = last == NULL;
        }
        more = !found && (n > 0 || (n < 0 && count != 0 && (errno == EINTR || errno == EAGAIN)));
    }
    return found;
}

// Runs EXE on DIR's database with OPTION, if there is one, and has it read SQL, a file. Its output goes to OUT.
static bool wf_sq_run(const char* exe, const char* option, const char* dir, const char* sql, const char* out, const char* log)
{
    char* av[12] = { (char*)exe, "-batch", "-bail", "-noheader", "-list", "-init", "/dev/null" };
    uint32_t k = 7u;
    if (option != NULL)
    {
        av[k++] = (char*)option;
    }
    av[k] = "test.db";
    return wf_run_proc(av, dir, sql, out, log, NULL, 0u, BUSTER_WF_SQ_SECONDS) == 0;
}

// Whether a process of its own reads the rows from DIR's database, whose journal has MODE. STEP names the reading's files.
static bool wf_sq_reads(const char* exe, const char* dir, const char* mode, const char* step)
{
    char sql[PATH_MAX], out[PATH_MAX], want[PATH_MAX], log[PATH_MAX], text[sizeof(wf_sq_rows) + 16u];
    snprintf(sql, sizeof(sql), "%s/read.sql", dir);
    snprintf(out, sizeof(out), "%s/%s.out", dir, step);
    snprintf(want, sizeof(want), "%s/%s.want", dir, step);
    snprintf(log, sizeof(log), "%s/%s.log", dir, step);
    snprintf(text, sizeof(text), "%s\n%s", mode, wf_sq_rows);
    const bool ok = wf_write_text(sql, wf_sq_read) && wf_write_text(want, text) && wf_sq_run(exe, "-readonly", dir, sql, out, log) && wf_files_equal(out, want);
    if (!ok)
    {
        fprintf(stderr, "[sqlite] FAIL: %s isn't %s:\n", out, want);
        wf_print_file_tail(out, 4096u);
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

static bool wf_sq_commit(const char* exe, const char* dir)
{
    char sql[PATH_MAX], out[PATH_MAX], log[PATH_MAX], text[sizeof(wf_sq_write) + 64u];
    snprintf(sql, sizeof(sql), "%s/write.sql", dir);
    snprintf(out, sizeof(out), "%s/write.out", dir);
    snprintf(log, sizeof(log), "%s/write.log", dir);
    snprintf(text, sizeof(text), "PRAGMA journal_mode=DELETE;\n%s", wf_sq_write);
    bool ok = wf_write_text(sql, text) && wf_sq_run(exe, NULL, dir, sql, out, log);
    if (!ok)
    {
        fprintf(stderr, "[sqlite] FAIL: the transactions of %s:\n", sql);
        wf_print_file_tail(log, 2048u);
    }
    return ok && wf_sq_reads(exe, dir, "delete", "read");
}

static bool wf_sq_send(int fd, const char* text)
{
    const size_t length = strlen(text);
    return write(fd, text, length) == (ssize_t)length;
}

static bool wf_sq_wal(const char* exe, const char* dir)
{
    char in_path[PATH_MAX], out_path[PATH_MAX], log[PATH_MAX], said[256] = "";
    snprintf(in_path, sizeof(in_path), "%s/write.in", dir);
    snprintf(out_path, sizeof(out_path), "%s/write.out", dir);
    snprintf(log, sizeof(log), "%s/write.log", dir);
    // The writer reads one pipe and prints to the other. This process reads and writes the first, so that opening it doesn't wait for the
    // writer and sending to a writer that ended is no signal. No child inherits either.
    bool ok = mkfifo(in_path, 0600) == 0 && mkfifo(out_path, 0600) == 0;
    int in = ok ? open(in_path, O_RDWR | O_CLOEXEC) : -1;
    const int out = ok ? open(out_path, O_RDONLY | O_NONBLOCK | O_CLOEXEC) : -1;
    ok = in >= 0 && out >= 0;
    char* av[] = { (char*)exe, "-batch", "-bail", "-noheader", "-list", "-init", "/dev/null", "test.db", NULL };
    const pid_t writer = ok ? wf_spawn_proc(av, dir, in_path, out_path, log, NULL, 0u, BUSTER_WF_SQ_SECONDS) : -1;
    ok = writer > 0 && wf_sq_send(in, "PRAGMA journal_mode=WAL;\nPRAGMA wal_autocheckpoint=0;\n") && wf_sq_send(in, wf_sq_write) &&
         wf_sq_receive(out, "committed\n", said, sizeof(said)) && strcmp(said, "wal\n0\ncommitted\n") == 0;
    if (!ok)
    {
        fprintf(stderr, "[sqlite] FAIL: the writer in %s didn't commit to a write-ahead log. It printed:\n%s", dir, said);
        wf_print_file_tail(log, 2048u);
    }
    ok = ok && wf_sq_reads(exe, dir, "wal", "open");
    // busy|frames in the log|frames copied: not busy, and all of at least one.
    said[0] = '\0';
    if (ok)
    {
        ok = wf_sq_send(in, "PRAGMA wal_checkpoint(FULL);\n");
        close(in);
        in = -1;
        unsigned int frames = 0u;
        unsigned int copied = 0u;
        int length = 0;
        ok = ok && wf_sq_receive(out, NULL, said, sizeof(said)) && sscanf(said, "0|%u|%u\n%n", &frames, &copied, &length) == 2 && length > 0 && said[length] == '\0' &&
             frames != 0u && frames == copied;
        if (!ok)
        {
            fprintf(stderr, "[sqlite] FAIL: the checkpoint in %s printed: %s\n", dir, said);
            wf_print_file_tail(log, 2048u);
        }
    }
    if (in >= 0)
    {
        close(in);
    }
    if (out >= 0)
    {
        close(out);
    }
    ok = (writer <= 0 || wf_wait_proc(writer) == 0) && ok;
    return ok && wf_sq_reads(exe, dir, "wal", "reopened");
}

// Both scenarios with the COUNT shells of EXES, which NAMES name.
static bool wf_sqlite_on_disk(const WfGateCfg* cfg, const char* const* exes, const char* const* names, uint32_t count)
{
    static const char* const scenarios[2] = { "commit", "wal" };
    const double start = wf_now_sec();
    bool ok = true;
    for (uint32_t e = 0u; e < count; e += 1u)
    {
        for (uint32_t s = 0u; s < 2u; s += 1u)
        {
            // A new directory each time: in a --tmp that an earlier run used, its database and pipes are still there.
            char dir[PATH_MAX];
            snprintf(dir, sizeof(dir), "%s/sqlite_disk", cfg->tmp_dir);
            bool passed = wf_mkdir_p(dir);
            snprintf(dir, sizeof(dir), "%s/sqlite_disk/%s_%s_XXXXXX", cfg->tmp_dir, names[e], scenarios[s]);
            passed = passed && mkdtemp(dir) != NULL && (s == 0u ? wf_sq_commit(exes[e], dir) : wf_sq_wal(exes[e], dir));
            if (!passed)
            {
                fprintf(stderr, "[sqlite] FAIL: %s on disk, %s (#5635)\n", scenarios[s], names[e]);
            }
            ok = ok && passed;
        }
    }
    if (ok)
    {
        printf("  [sqlite] sys0 on disk: commit and wal, read by other processes, PASS with %u shells in %.2f s (#5635)\n", count, wf_now_sec() - start);
    }
    return ok;
}
