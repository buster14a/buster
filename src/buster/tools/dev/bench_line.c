// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_bench's line for the 9700X, part of tools/dev/bench.c: which comparison asks for the machine next
// (docs/commands/wavefront-timing.md, "Waiting for a turn"). --sweep, --linker and --build-times all stand in it. Only
// exclusive.sh grants the machine, for one hold at a time, and everything else that wants it asks there as before.
//
// The comparison with the least time left goes first, so a sweep of a minute doesn't wait for a linker comparison of a hundred.
// Every fourth turn goes to the one that joined the line first, until that is finished. So the oldest always gets on, and each one is
// the oldest some day. That isn't the one that has gone longest without a turn: long ones that share those turns all end later
// (docs/measurements/wf-bench-line-2026-12-28 in buster-performance). Only the first in line asks exclusive.sh, so whoever else waits there has one of these holds before them at most, and not one for each comparison.
//
// The line is a directory. Each controller has a ticket there with its time left, and keeps the ticket's file locked while it lives,
// so a ticket that can be locked is a dead one's and is removed. `front` is locked by the one whose turn it is, from before it asks
// for the machine until its hold has ended. The others sleep in that lock and nobody polls. When it's free each looks through the
// tickets, and only the first keeps it. The kernel gives every lock back when its process ends, however that happens. A process that
// is stopped while it has the turn keeps the front, and everybody waits: `front` says which process it is, and ending it frees the line.
// Its hold, if there is one, goes on to its end under exclusive.sh's lock, which nothing here touches.
// Layout: the tickets; who is first; joining, waiting for a turn and giving it back; the self-test.

#include <dirent.h>
#include <sys/file.h>

#define BUSTER_WFL_OLDEST 4u // every so many turns the one that joined first is first
#define BUSTER_WFL_STUCK_NS UINT64_C(60000000000) // whoever is first and doesn't take a free front for so long is passed over

typedef struct WflTicket WflTicket;
struct WflTicket
{
    uint64_t joined;
    double left; // seconds of the machine, about
    int waits;   // for a turn, not during its own hold or a pause
};

typedef struct WflLine WflLine;
struct WflLine
{
    const char* directory;
    const char* name; // of its ticket
    uint64_t joined;
    int ticket;
    int front;
};

// What `front` says: how many turns there were, when the last one began or ended, and whose it is or was.
typedef struct WflFront WflFront;
struct WflFront
{
    unsigned long long turns;
    unsigned long long at;
    long process;
};

static void wfl_lock(int file, const char* what)
{
    int status = -1;
    do
    {
        status = flock(file, LOCK_EX);
    }
    while (status != 0 && errno == EINTR);
    if (status != 0)
    {
        wfb_corpora_die("can't lock %s: %s", what, strerror(errno));
    }
}

static void wfl_nap(unsigned milliseconds)
{
    struct timespec left = { .tv_sec = milliseconds / 1000u, .tv_nsec = (long)(milliseconds % 1000u) * 1000000L };
    while (nanosleep(&left, &left) != 0 && errno == EINTR)
    {
    }
}

// A ticket is always as long, so that a new one covers the old one whole.
static void wfl_write_ticket(const WflLine* line, double left, bool waits)
{
    char text[64];
    const int length = snprintf(text, sizeof(text), "%020llu %012.1f %d\n", (unsigned long long)line->joined, left, waits ? 1 : 0);
    if (pwrite(line->ticket, text, (size_t)length, 0) != length)
    {
        wfb_corpora_die("can't write a ticket in %s: %s", line->directory, strerror(errno));
    }
}

static bool wfl_read_ticket(int file, WflTicket* ticket)
{
    char text[64];
    const ssize_t length = pread(file, text, sizeof(text) - 1u, 0);
    unsigned long long joined = 0u;
    text[length > 0 ? length : 0] = '\0';
    const bool read = sscanf(text, "%llu %lf %d", &joined, &ticket->left, &ticket->waits) == 3;
    ticket->joined = joined;
    return read;
}

static WflFront wfl_read_front(int file)
{
    char text[64];
    const ssize_t length = pread(file, text, sizeof(text) - 1u, 0);
    WflFront front = { 0 };
    text[length > 0 ? length : 0] = '\0';
    if (sscanf(text, "%llu %llu %ld", &front.turns, &front.at, &front.process) != 3)
    {
        front = (WflFront){ 0 };
    }
    return front;
}

static void wfl_write_front(int file, WflFront front)
{
    char text[64];
    const int length = snprintf(text, sizeof(text), "%020llu %020llu %010ld\n", front.turns, front.at, (long)getpid());
    if (pwrite(file, text, (size_t)length, 0) != length)
    {
        wfb_corpora_die("can't write whose turn it was: %s", strerror(errno));
    }
}

// Whether A goes before B. Equal ones go in the order in which they came.
static bool wfl_before(const WflTicket* a, const WflTicket* b, bool oldest)
{
    return oldest || a->left == b->left ? a->joined < b->joined : a->left < b->left;
}

// The name of the ticket that is first at this turn, or an empty one. It removes the tickets of controllers that are gone.
static const char* wfl_first(const char* directory, unsigned long long turn)
{
    const bool oldest = turn % BUSTER_WFL_OLDEST == BUSTER_WFL_OLDEST - 1u;
    const char* first = "";
    WflTicket best = { 0 };
    DIR* const tickets = opendir(directory);
    if (tickets == NULL)
    {
        wfb_corpora_die("can't read %s: %s", directory, strerror(errno));
    }
    for (struct dirent* entry = readdir(tickets); entry != NULL; entry = readdir(tickets))
    {
        const char* const end = strrchr(entry->d_name, '.');
        const int file = end != NULL && strcmp(end, ".ticket") == 0 ? openat(dirfd(tickets), entry->d_name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW) : -1;
        WflTicket ticket = { 0 };
        if (file >= 0 && flock(file, LOCK_SH | LOCK_NB) == 0)
        {
            (void)unlinkat(dirfd(tickets), entry->d_name, 0);
        }
        else if (file >= 0 && wfl_read_ticket(file, &ticket) && ticket.waits != 0 && (first[0] == '\0' || wfl_before(&ticket, &best, oldest)))
        {
            first = wfb_text("%s", entry->d_name);
            best = ticket;
        }
        if (file >= 0)
        {
            close(file);
        }
    }
    closedir(tickets);
    return first;
}

// Joins the line in `directory`. Its two files belong to this controller alone: a hold doesn't inherit them.
static WflLine wfl_join(const char* directory)
{
    WflLine line = { .directory = directory, .joined = wfb_now_ns() };
    line.name = wfb_text("%020llu-%ld.ticket", (unsigned long long)line.joined, (long)getpid());
    const char* const path = wfb_text("%s/%s", directory, line.name);
    const char* const unready = wfb_text("%s.new", path);
    const char* const front = wfb_text("%s/front", directory);
    if (mkdir(directory, 0700) != 0 && errno != EEXIST)
    {
        wfb_corpora_die("can't make %s: %s", directory, strerror(errno));
    }
    line.ticket = open(unready, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    line.front = open(front, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (line.ticket < 0 || line.front < 0)
    {
        wfb_corpora_die("can't join the line in %s: %s", directory, strerror(errno));
    }
    // Locked before it has the name that others look for, or they would take it for a dead one's.
    wfl_lock(line.ticket, unready);
    wfl_write_ticket(&line, 0.0, false);
    if (rename(unready, path) != 0)
    {
        wfb_corpora_die("can't join the line in %s: %s", directory, strerror(errno));
    }
    return line;
}

// Waits until it's the turn of this controller, which has about `left` seconds of the machine to go, and says how long that took.
static double wfl_wait(const WflLine* line, double left)
{
    const uint64_t start = wfb_now_ns();
    wfl_write_ticket(line, left, true);
    unsigned nap = 1u;
    bool mine = false;
    while (!mine)
    {
        wfl_lock(line->front, "the front of the line");
        const WflFront last = wfl_read_front(line->front);
        const uint64_t now = wfb_now_ns();
        // Whoever is first sleeps in the same lock and has it in a moment. If it doesn't come, somebody has stopped it in its wait.
        mine = strcmp(wfl_first(line->directory, last.turns), line->name) == 0 || now - last.at > BUSTER_WFL_STUCK_NS;
        if (mine)
        {
            wfl_write_ticket(line, left, false);
            wfl_write_front(line->front, (WflFront){ .turns = last.turns + 1u, .at = now });
        }
        else
        {
            (void)flock(line->front, LOCK_UN);
            wfl_nap(nap);
            nap = nap < 1000u ? 2u * nap : nap;
        }
    }
    return 1e-9 * (double)(wfb_now_ns() - start);
}

// Gives the turn back after a hold, with about `left` seconds still to go, or 0 if it doesn't want another turn now. It's in line
// again before the front is free, or the next one would be chosen without it. Who waits for the machine at exclusive.sh has it by
// then, before anybody here asks.
static void wfl_done(const WflLine* line, double left)
{
    wfl_nap(100u);
    wfl_write_ticket(line, left, left > 0.0);
    wfl_write_front(line->front, (WflFront){ .turns = wfl_read_front(line->front).turns, .at = wfb_now_ns() });
    (void)flock(line->front, LOCK_UN);
}

static void wfl_leave(const WflLine* line)
{
    (void)unlink(wfb_text("%s/%s", line->directory, line->name));
    close(line->ticket);
    close(line->front);
}

// ---------------------------------------------------------------------------
// The self-test
// ---------------------------------------------------------------------------

// A ticket as if its controller had joined at `joined`.
static WflLine wfl_test_ticket(const char* directory, uint64_t joined, double left, bool waits)
{
    WflLine line = wfl_join(directory);
    line.joined = joined;
    wfl_write_ticket(&line, left, waits);
    return line;
}

static bool wfl_test_order(const char* directory)
{
    WflLine lines[5];
    lines[0] = wfl_test_ticket(directory, 10u, 6000.0, true);
    lines[1] = wfl_test_ticket(directory, 20u, 42.0, true);
    lines[2] = wfl_test_ticket(directory, 30u, 90.0, true);
    lines[3] = wfl_test_ticket(directory, 40u, 42.0, true);
    lines[4] = wfl_test_ticket(directory, 5u, 1.0, false); // has a turn or pauses
    bool ok = true;
    for (unsigned long long turn = 0u; turn < 2u * BUSTER_WFL_OLDEST; turn += 1u)
    {
        const uint32_t first = turn % BUSTER_WFL_OLDEST == 3u ? 0u : 1u;
        ok = ok && strcmp(wfl_first(directory, turn), lines[first].name) == 0;
    }
    // One whose process has ended is passed over, and its ticket goes. One that nobody can read is only passed over.
    const char* const dead = wfb_text("%s/%s", directory, lines[1].name);
    close(lines[1].ticket);
    ok = ok && strcmp(wfl_first(directory, 0u), lines[3].name) == 0 && access(dead, F_OK) != 0;
    ok = ok && ftruncate(lines[3].ticket, 3) == 0 && strcmp(wfl_first(directory, 0u), lines[2].name) == 0;
    ok = ok && access(wfb_text("%s/%s", directory, lines[3].name), F_OK) == 0;
    // Longer to go than before: it isn't first any more. The oldest has its turns until it's finished, and then the next one is the oldest.
    wfl_write_ticket(&lines[2], 7000.0, true);
    const WflLine young = wfl_test_ticket(directory, 50u, 8000.0, true);
    ok = ok && strcmp(wfl_first(directory, 0u), lines[0].name) == 0 && strcmp(wfl_first(directory, 3u), lines[0].name) == 0 && strcmp(wfl_first(directory, 7u), lines[0].name) == 0;
    wfl_write_ticket(&lines[0], 0.0, false);
    ok = ok && strcmp(wfl_first(directory, 3u), lines[2].name) == 0;
    wfl_leave(&young);
    ok = ok && fcntl(lines[0].ticket, F_GETFD) == FD_CLOEXEC && fcntl(lines[0].front, F_GETFD) == FD_CLOEXEC;
    close(lines[1].front);
    for (uint32_t i = 0u; i < 5u; i += 1u)
    {
        if (i != 1u)
        {
            wfl_leave(&lines[i]);
        }
    }
    return ok && wfl_first(directory, 0u)[0] == '\0';
}

// A controller that writes its letter at each of its turns, and is stopped in the middle of the last one if that's asked.
static pid_t wfl_test_controller(const char* directory, const char* log, char letter, unsigned turns, double seconds, bool stops)
{
    const pid_t child = fork();
    if (child == 0)
    {
        const WflLine line = wfl_join(directory);
        const int busy = open(wfb_text("%s.busy", log), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        const int file = open(log, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        bool ok = busy >= 0 && file >= 0;
        for (unsigned turn = 0u; ok && turn < turns; turn += 1u)
        {
            (void)wfl_wait(&line, seconds * (turns - turn));
            // Nobody else has a turn now.
            ok = flock(busy, LOCK_EX | LOCK_NB) == 0 && write(file, &letter, 1u) == 1;
            if (stops && turn + 1u == turns)
            {
                (void)raise(SIGSTOP);
            }
            wfl_nap(5u);
            ok = ok && flock(busy, LOCK_UN) == 0;
            wfl_done(&line, seconds * (turns - turn - 1u));
        }
        wfl_leave(&line);
        _exit(ok ? 0 : 1);
    }
    return child;
}

// How many of the tickets say that their controllers wait, or with ALL how many files there are besides the front.
static uint32_t wfl_test_count(const char* directory, bool all)
{
    uint32_t count = 0u;
    DIR* const tickets = opendir(directory);
    for (struct dirent* entry = tickets != NULL ? readdir(tickets) : NULL; entry != NULL; entry = readdir(tickets))
    {
        const bool named = entry->d_name[0] != '.' && strcmp(entry->d_name, "front") != 0;
        const int file = named ? openat(dirfd(tickets), entry->d_name, O_RDONLY | O_CLOEXEC) : -1;
        WflTicket ticket = { 0 };
        count += named && (all || (file >= 0 && wfl_read_ticket(file, &ticket) && ticket.waits != 0)) ? 1u : 0u;
        if (file >= 0)
        {
            close(file);
        }
    }
    if (tickets != NULL)
    {
        closedir(tickets);
    }
    return count;
}

// Three controllers with 6, 2 and 3 turns to go, of which the last is stopped in its third. All wait before the first turn: this
// process has it. The shortest is first and the one that came first has every fourth turn. The one that is stopped has the front, so
// nobody goes on until the process that `front` names is ended.
static bool wfl_test_turns(const char* directory, const char* log)
{
    const WflLine line = wfl_join(directory);
    (void)wfl_wait(&line, 0.0);
    pid_t children[3];
    const char* const letters = "abc";
    static const unsigned turns[3] = { 6u, 2u, 3u };
    bool ok = true;
    for (uint32_t i = 0u; i < 3u; i += 1u)
    {
        children[i] = wfl_test_controller(directory, log, letters[i], turns[i], 10.0, i == 2u);
        // Its ticket says that it waits, before the next one comes.
        for (unsigned tries = 0u; ok && children[i] > 0 && wfl_test_count(directory, false) != i + 1u; tries += 1u)
        {
            ok = tries < 1000u;
            wfl_nap(5u);
        }
        ok = ok && children[i] > 0;
    }
    wfl_done(&line, 0.0);
    int stopped = 0;
    struct stat before = { 0 };
    struct stat after = { 0 };
    ok = ok && waitpid(children[2], &stopped, WUNTRACED) == children[2] && WIFSTOPPED(stopped) && stat(log, &before) == 0;
    wfl_nap(150u);
    ok = ok && stat(log, &after) == 0 && before.st_size == 6 && after.st_size == 6 && wfl_read_front(line.front).process == (long)children[2];
    if (children[2] > 0)
    {
        (void)kill(children[2], SIGKILL);
    }
    wfl_leave(&line);
    for (uint32_t i = 0u; i < 3u; i += 1u)
    {
        int status = 0;
        const bool ended = children[i] > 0 && waitpid(children[i], &status, 0) == children[i];
        ok = ok && ended && (i == 2u ? WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL : WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
    // This process had turn 0. Turns 3 and 7 are the oldest's.
    char order[32] = { 0 };
    const int file = open(log, O_RDONLY | O_CLOEXEC);
    ok = ok && file >= 0 && read(file, order, sizeof(order) - 1u) == 11 && strcmp(order, "bbacccaaaaa") == 0;
    if (file >= 0)
    {
        close(file);
    }
    return ok && wfl_first(directory, 0u)[0] == '\0' && wfl_test_count(directory, true) == 0u;
}

// Someone is first and never comes, since it was stopped in its wait. The next one goes once nobody has had a turn for a minute. After its turn
// it's in line again if it has more to do.
static bool wfl_test_stuck(const char* directory)
{
    const WflLine stopped = wfl_test_ticket(directory, 1u, 1.0, true);
    const WflLine line = wfl_join(directory);
    wfl_write_front(line.front, (WflFront){ .turns = 4u, .at = wfb_now_ns() - BUSTER_WFL_STUCK_NS + UINT64_C(300000000) });
    const double waited = wfl_wait(&line, 100.0);
    const bool ok = waited > 0.2 && waited < 30.0 && wfl_read_front(line.front).turns == 5u && wfl_test_count(directory, false) == 1u;
    wfl_done(&line, 50.0);
    const bool again = wfl_test_count(directory, false) == 2u;
    wfl_leave(&line);
    wfl_leave(&stopped);
    return ok && again;
}

static bool wfl_test(const char* work)
{
    // A line that keeps somebody for ever ends the self-test, which takes two seconds here.
    (void)alarm(60u);
    bool ok = wfl_test_order(wfb_text("%s/line-order", work));
    ok = wfl_test_turns(wfb_text("%s/line-turns", work), wfb_text("%s/line-log", work)) && ok;
    ok = wfl_test_stuck(wfb_text("%s/line-stuck", work)) && ok;
    (void)alarm(0u);
    return ok;
}
