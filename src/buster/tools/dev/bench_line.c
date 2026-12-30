// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_bench's line for the 9700X, part of tools/dev/bench.c: which comparison has the machine's next hold
// (docs/commands/wavefront-timing.md, "Waiting for a turn"). --sweep, --linker and --build-times all stand in it. Only
// exclusive.sh grants the machine, for one hold at a time, and serves everybody in the order in which they asked.
//
// Every comparison asks exclusive.sh itself, and always has one request there while it has work. But a request isn't for its own hold: when
// it's granted, it does the hold of the comparison with the least time left. So the line keeps as many places at exclusive.sh as it has
// comparisons, whoever else asks there, and a sweep of a minute still doesn't wait for a linker comparison of a hundred. The first version let
// only one of them ask at a time. While five comparisons from before the line asked for themselves, all in the line shared one place in six
// (docs/measurements/wf-bench-line-2026-12-28 in buster-performance).
//
// Every fourth turn goes to the one that joined the line first, until that is finished. So the oldest always gets on, and each one is
// the oldest some day. That isn't the one that has gone longest without a turn: long ones that share those turns all end later.
//
// A job of CI that waits goes before all of them, by the owner's word of December 29, 2026: a request that is granted meanwhile gives the
// machine back and asks again. exclusive.sh serves CI like everybody else, so each job had waited for as long as a dozen comparisons took. In one night
// CI waited five hours for 13 minutes of work, and two of its eight runs were completed.
//
// The line is a directory. Each controller has a ticket there, with its time left and how to do a hold of its, and keeps the ticket's file
// locked while it lives. So a ticket that can be locked is a dead one's and is removed. Whoever serves a turn has the machine, so there is
// only one at a time. It chooses a ticket, notes that its controller doesn't wait any more, does the hold, and tells the controller the
// status by a signal, with the number of the turn, so that a late one isn't taken for another hold's. Nobody polls. A controller that is
// stopped gets one hold and isn't chosen again before it goes on. If the server dies, the controller's own request comes back some day and
// finds that out. None of this says that anything was timed: only the samples and their receipts do.
//
// A hold is the comparison's own in everything but its parent, which has the machine's lock: it has its controller's environment,
// directory, CPUs, limits, priority and output (wfl_adopt), or it doesn't start. What exclusive.sh sets on its way to a hold stays as it has set
// it. That is one variable today, BUSTER_9700X_HELD. A ticket has a command that others run. So the line and its files
// belong to one user and nobody else may read or write there (wfl_expect_private).
//
// A comparison that is finished ends at once and takes its ticket along, so nothing does a hold of its again. Its last request stays at
// exclusive.sh and serves whoever is first then, or nobody if its wf_bench is gone.
// Layout: the tickets; who is first; serving a turn; joining and waiting for a hold; the self-test.

#include <dirent.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/pidfd.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>

#define BUSTER_WFL_OLDEST 4u // every so many turns the one that joined first is first
#define BUSTER_WFL_AGAIN_MS 500u // so long a server waits for the one that it has served to come back into the line
#define BUSTER_WFL_LOOK_S 300 // so often a controller that hears nothing looks what has become of its hold
#define BUSTER_WFL_NO_HOLD 126 // the status of a hold that didn't start
#define BUSTER_WFL_ASKED "BUSTER_WFL_ASKED"
#define BUSTER_WFL_CI_LOCK "BUSTER_WFL_CI_LOCK" // names the lock that CI asks for in a trial
#define BUSTER_WFL_GIVES 60u // so often in a row the machine is given back for a job of CI. One that doesn't take it then is stuck
#define BUSTER_WFL_ENDED (SIGRTMIN + 3) // tells a controller that a hold of its has ended, with the status

typedef struct WflTicket WflTicket;
struct WflTicket
{
    uint64_t joined;
    uint64_t asked; // since when it waits
    double left;    // seconds of the machine, about
    int waits;      // for a hold, not during one or a pause
    long controller;
    unsigned turn;  // of the controller, counted from 1
    char hold[3u * 4096u]; // the command that does one
};

typedef struct WflLine WflLine;
struct WflLine
{
    const char* directory;
    const char* name; // of its ticket
    const char* self; // this program, and the comparison's directory, from anywhere
    const char* comparison;
    uint64_t joined;
    int ticket;
    unsigned turn;
    pid_t request; // at exclusive.sh, or 0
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

// Its controller and a server both write a ticket. Each has this lock for as long as it reads one and writes it back. It's independent of the
// one by which the controller lives.
static void wfl_edit(int file, bool begins)
{
    struct flock range = { .l_type = begins ? F_WRLCK : F_UNLCK, .l_whence = SEEK_SET };
    int status = -1;
    do
    {
        status = fcntl(file, F_OFD_SETLKW, &range);
    }
    while (status != 0 && errno == EINTR);
    if (status != 0)
    {
        wfb_corpora_die("can't lock a ticket: %s", strerror(errno));
    }
}

// Ends this process if the line isn't this user's alone.
static void wfl_expect_private(const char* directory)
{
    struct stat status;
    if (lstat(directory, &status) != 0 || !S_ISDIR(status.st_mode) || status.st_uid != geteuid() || (status.st_mode & 077u) != 0u)
    {
        wfb_corpora_die("%s has to be a directory of this user's that nobody else can use", directory);
    }
}

// The first line of a ticket is always as long, so that a new one covers the old one whole. The command behind it can change its length.
static void wfl_write_ticket(int file, const WflTicket* ticket)
{
    char text[sizeof(ticket->hold) + 128u];
    const int length = snprintf(text, sizeof(text), "%020llu %020llu %012.1f %d %010ld %010u\n%s\n", (unsigned long long)ticket->joined, (unsigned long long)ticket->asked, ticket->left,
                                ticket->waits, ticket->controller, ticket->turn, ticket->hold);
    if (length >= (int)sizeof(text) || pwrite(file, text, (size_t)length, 0) != length || ftruncate(file, length) != 0)
    {
        wfb_corpora_die("can't write a ticket: %s", strerror(errno));
    }
}

static bool wfl_read_ticket(int file, WflTicket* ticket)
{
    char text[sizeof(ticket->hold) + 128u];
    const ssize_t length = pread(file, text, sizeof(text) - 1u, 0);
    unsigned long long joined = 0u;
    unsigned long long asked = 0u;
    int start = 0;
    text[length > 0 ? length : 0] = '\0';
    bool read = sscanf(text, "%llu %llu %lf %d %ld %u%n", &joined, &asked, &ticket->left, &ticket->waits, &ticket->controller, &ticket->turn, &start) == 6 && text[start] == '\n';
    const size_t size = read ? strlen(text + start + 1) : 0u;
    read = read && size > 1u && size <= sizeof(ticket->hold) && text[(size_t)start + size] == '\n';
    if (read)
    {
        memcpy(ticket->hold, text + start + 1, size - 1u);
        ticket->hold[size - 1u] = '\0';
        ticket->joined = joined;
        ticket->asked = asked;
    }
    return read;
}

// Whether A goes before B. Equal ones go in the order in which they came.
static bool wfl_before(const WflTicket* a, const WflTicket* b, bool oldest)
{
    return oldest || a->left == b->left ? a->joined < b->joined : a->left < b->left;
}

// The name of the ticket that is first at this turn, or an empty one. It removes the tickets of controllers that are gone.
static const char* wfl_first(const char* directory, unsigned long long turn, WflTicket* best)
{
    const bool oldest = turn % BUSTER_WFL_OLDEST == BUSTER_WFL_OLDEST - 1u;
    const char* first = "";
    DIR* const tickets = opendir(directory);
    if (tickets == NULL)
    {
        wfb_corpora_die("can't read %s: %s", directory, strerror(errno));
    }
    for (struct dirent* entry = readdir(tickets); entry != NULL; entry = readdir(tickets))
    {
        const char* const end = strrchr(entry->d_name, '.');
        const int file = end != NULL && strcmp(end, ".ticket") == 0 ? openat(dirfd(tickets), entry->d_name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW) : -1;
        WflTicket ticket;
        if (file >= 0 && flock(file, LOCK_SH | LOCK_NB) == 0)
        {
            (void)unlinkat(dirfd(tickets), entry->d_name, 0);
        }
        else if (file >= 0 && wfl_read_ticket(file, &ticket) && ticket.waits != 0 && (first[0] == '\0' || wfl_before(&ticket, best, oldest)))
        {
            first = wfb_text("%s", entry->d_name);
            *best = ticket;
        }
        if (file >= 0)
        {
            close(file);
        }
    }
    closedir(tickets);
    return first;
}

// ---------------------------------------------------------------------------
// Serving a turn
// ---------------------------------------------------------------------------

// The CPUs, the priority and the limits of a process.
typedef struct WflBounds WflBounds;
struct WflBounds
{
    cpu_set_t cpus;
    struct rlimit limits[RLIM_NLIMITS];
    int priority;
    int unused; // so that every byte has a value
};

static bool wfl_bounds(pid_t process, WflBounds* bounds)
{
    memset(bounds, 0, sizeof(*bounds));
    bool good = sched_getaffinity(process, sizeof(bounds->cpus), &bounds->cpus) == 0;
    errno = 0;
    bounds->priority = getpriority(PRIO_PROCESS, (id_t)process);
    good = good && errno == 0;
    for (int which = 0; good && which < RLIM_NLIMITS; which += 1)
    {
        good = prlimit(process, (__rlimit_resource_t)which, NULL, &bounds->limits[which]) == 0;
    }
    return good;
}

// Notes for the server how this process is bounded as it asks. What is different when the request is granted, exclusive.sh has changed.
static bool wfl_note_bounds(void)
{
    WflBounds bounds;
    char text[2u * sizeof(bounds) + 1u];
    const bool good = wfl_bounds(0, &bounds);
    for (size_t i = 0u; i < sizeof(bounds); i += 1u)
    {
        snprintf(text + 2u * i, 3u, "%02x", ((const unsigned char*)&bounds)[i]);
    }
    return good && setenv(BUSTER_WFL_ASKED, text, 1) == 0;
}

static bool wfl_noted_bounds(WflBounds* bounds)
{
    const char* const text = getenv(BUSTER_WFL_ASKED);
    bool good = text != NULL && strlen(text) == 2u * sizeof(*bounds);
    for (size_t i = 0u; good && i < sizeof(*bounds); i += 1u)
    {
        unsigned byte = 0u;
        good = sscanf(text + 2u * i, "%2x", &byte) == 1;
        ((unsigned char*)bounds)[i] = (unsigned char)byte;
    }
    return good;
}

// Gives this process the CPUs, the priority and the limits of the controller, but for those that exclusive.sh has changed.
static bool wfl_adopt_bounds(pid_t controller)
{
    WflBounds asked;
    WflBounds mine;
    WflBounds its;
    bool good = wfl_noted_bounds(&asked) && wfl_bounds(0, &mine) && wfl_bounds(controller, &its);
    good = good && (!CPU_EQUAL(&asked.cpus, &mine.cpus) || sched_setaffinity(0, sizeof(its.cpus), &its.cpus) == 0);
    good = good && (asked.priority != mine.priority || setpriority(PRIO_PROCESS, 0, its.priority) == 0);
    for (int which = 0; good && which < RLIM_NLIMITS; which += 1)
    {
        good = memcmp(&asked.limits[which], &mine.limits[which], sizeof(struct rlimit)) != 0 || setrlimit((__rlimit_resource_t)which, &its.limits[which]) == 0;
    }
    return good;
}

// Gives this process the bounds and the directory of the controller, and says what environment that was started with, with exclusive.sh's own
// variables as they are here. Or NULL if one of them can't be had.
static char** wfl_adopt(long controller)
{
    static const char wrapper[] = "BUSTER_9700X_";
    static char text[1u << 20];
    static char* environment[4096];
    const size_t room = sizeof(environment) / sizeof(environment[0]);
    const int file = open(wfb_text("/proc/%ld/environ", controller), O_RDONLY | O_CLOEXEC);
    size_t size = 0u;
    ssize_t got = file >= 0 ? 1 : -1;
    while (got > 0 && size < sizeof(text) - 1u)
    {
        got = read(file, text + size, sizeof(text) - 1u - size);
        size += got > 0 ? (size_t)got : 0u;
    }
    if (file >= 0)
    {
        close(file);
    }
    bool good = got == 0 && chdir(wfb_text("/proc/%ld/cwd", controller)) == 0 && wfl_adopt_bounds((pid_t)controller);
    size_t count = 0u;
    for (size_t at = 0u; good && at < size; at += strlen(text + at) + 1u)
    {
        good = count + 1u < room;
        if (good && strncmp(text + at, wrapper, sizeof(wrapper) - 1u) != 0)
        {
            environment[count] = text + at;
            count += 1u;
        }
    }
    for (char** at = environ; good && *at != NULL; at += 1)
    {
        good = count + 1u < room;
        if (good && strncmp(*at, wrapper, sizeof(wrapper) - 1u) == 0)
        {
            environment[count] = *at;
            count += 1u;
        }
    }
    environment[count] = NULL;
    return good ? environment : NULL;
}

// Does a hold of the ticket's comparison, and gives its status. What it writes goes where its controller writes.
static int wfl_hold(const WflTicket* ticket)
{
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        const char* const owner = wfb_corpora_setting("EXCLUSIVE_OWNER", "nobody");
        // Without its log a hold would be done and nobody would see what it said, so it isn't done.
        bool good = true;
        for (int output = 1; good && output <= 2; output += 1)
        {
            const int there = open(wfb_text("/proc/%ld/fd/%d", ticket->controller, output), O_WRONLY | O_APPEND | O_CLOEXEC | O_NOCTTY);
            good = there >= 0 && dup2(there, output) == output;
        }
        good = good && dprintf(1, "line: its turn after %.1f s, with about %.0f s to go, by the request of %s\n", 1e-9 * (double)(wfb_now_ns() - ticket->asked), ticket->left, owner) > 0;
        char** const environment = good ? wfl_adopt(ticket->controller) : NULL;
        if (environment != NULL)
        {
            execle("/bin/sh", "sh", "-c", ticket->hold, (char*)NULL, environment);
        }
        dprintf(2, "line: a hold of controller %ld can't have its %s: %s\n", ticket->controller, good ? "environment" : "output", strerror(errno));
        _exit(BUSTER_WFL_NO_HOLD);
    }
    int status = -1;
    while (child > 0 && waitpid(child, &status, 0) < 0 && errno == EINTR)
    {
    }
    return child > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

// What the signal says: the status of a hold, and of which turn. The turns come round again after eight million.
static int wfl_says(unsigned turn, int status)
{
    return (int)((turn & 0x7fffffu) << 8u) | (status & 255);
}

// Notes in the ticket that its hold begins now, if it's still the one that was chosen. PROCESS is its controller then: while nobody can lock the
// ticket, the number belongs to no other one.
static bool wfl_begin(int file, const WflTicket* chosen, int* process)
{
    WflTicket ticket;
    *process = pidfd_open((pid_t)chosen->controller, 0u);
    wfl_edit(file, true);
    const bool begins = *process >= 0 && flock(file, LOCK_SH | LOCK_NB) != 0 && wfl_read_ticket(file, &ticket) && ticket.waits != 0 && ticket.turn == chosen->turn && ticket.joined == chosen->joined;
    if (begins)
    {
        ticket.waits = 0;
        wfl_write_ticket(file, &ticket);
    }
    wfl_edit(file, false);
    return begins;
}

// Tells the controller that its hold has ended, and waits a moment for it to come back into the line if it has more to do.
static void wfl_end(int file, const char* path, const WflTicket* ticket, int process, int status)
{
    siginfo_t says = { .si_signo = BUSTER_WFL_ENDED, .si_code = SI_QUEUE };
    says.si_pid = getpid();
    says.si_uid = getuid();
    says.si_value.sival_int = wfl_says(ticket->turn, status);
    bool back = pidfd_send_signal(process, BUSTER_WFL_ENDED, &says, 0u) != 0;
    for (unsigned waited = 0u; !back && waited < BUSTER_WFL_AGAIN_MS; waited += 5u)
    {
        WflTicket now;
        wfl_nap(5u);
        wfl_edit(file, true);
        back = !wfl_read_ticket(file, &now) || now.waits != 0 || access(path, F_OK) != 0;
        wfl_edit(file, false);
    }
}

// Whether a job of CI waits for the machine, which this process has. The hook of CI's runner asks with `flock LOCK bash ...` and exclusive.sh with
// `flock 9`, so the command line tells them apart. Nothing is left behind by a job that ends while it waits, unlike the hook's file ci-waiting.
static bool wfl_ci_waits(void)
{
    const char* const lock = wfb_corpora_setting(BUSTER_WFL_CI_LOCK, "/var/lib/buster-9700x/lock");
    bool waits = false;
    DIR* const processes = opendir("/proc");
    for (struct dirent* entry = processes != NULL ? readdir(processes) : NULL; entry != NULL && !waits; entry = readdir(processes))
    {
        const bool numbered = entry->d_name[0] >= '1' && entry->d_name[0] <= '9';
        const int file = numbered ? open(wfb_text("/proc/%s/cmdline", entry->d_name), O_RDONLY | O_CLOEXEC) : -1;
        char words[4096] = "";
        const ssize_t length = file >= 0 ? read(file, words, sizeof(words) - 2u) : 0;
        const char* const name = strrchr(words, '/') != NULL ? strrchr(words, '/') + 1 : words;
        const char* const second = words + strlen(words) + 1u;
        waits = length > 0 && strcmp(name, "flock") == 0 && strcmp(second, lock) == 0 && second[strlen(second) + 1u] != '\0';
        if (file >= 0)
        {
            close(file);
        }
    }
    if (processes != NULL)
    {
        closedir(processes);
    }
    return waits;
}

// Whether this turn goes to a job of CI. The file `ci` of the line has how many went to one since the last hold.
static bool wfl_gives(const char* directory)
{
    const int file = open(wfb_text("%s/ci", directory), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    char text[16] = "";
    if (file < 0 || pread(file, text, sizeof(text) - 1u, 0) < 0)
    {
        wfb_corpora_die("can't read how often CI went first in %s: %s", directory, strerror(errno));
    }
    const unsigned long given = strtoul(text, NULL, 10);
    const bool gives = given < BUSTER_WFL_GIVES && wfl_ci_waits();
    const int length = snprintf(text, sizeof(text), "%08lu\n", gives ? given + 1u : 0u);
    if (pwrite(file, text, (size_t)length, 0) != length)
    {
        wfb_corpora_die("can't write how often CI went first: %s", strerror(errno));
    }
    close(file);
    return gives;
}

// Serves one turn, with the machine: `wf_bench --line serve DIRECTORY` under exclusive.sh. Its own status says only whether it could. If a job of
// CI waits, it does no hold, and its controller asks again.
static int wfl_serve(const char* directory)
{
    wfl_expect_private(directory);
    const int turns = open(wfb_text("%s/turns", directory), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    char text[32] = "";
    // It keeps this lock to its end, which says that a server lives. If exclusive.sh ever let two have the machine, they still wouldn't serve
    // at once.
    wfl_lock(turns, "the count of the turns");
    if (pread(turns, text, sizeof(text) - 1u, 0) < 0)
    {
        wfb_corpora_die("can't read whose turn it is in %s: %s", directory, strerror(errno));
    }
    const unsigned long long turn = strtoull(text, NULL, 10);
    bool served = wfl_gives(directory);
    if (served)
    {
        puts("line: a job of CI waits, so it goes first");
    }
    // One that ends or gives up between the two looks isn't the one any more.
    for (unsigned tries = 0u; !served && tries < 100u; tries += 1u)
    {
        WflTicket ticket = { 0 };
        const char* const name = wfl_first(directory, turn, &ticket);
        const char* const path = wfb_text("%s/%s", directory, name);
        const int file = name[0] != '\0' ? open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW) : -1;
        int process = -1;
        if (file >= 0 && wfl_begin(file, &ticket, &process))
        {
            const int length = snprintf(text, sizeof(text), "%020llu\n", turn + 1u);
            if (pwrite(turns, text, (size_t)length, 0) != length)
            {
                wfb_corpora_die("can't write whose turn it was: %s", strerror(errno));
            }
            wfl_end(file, path, &ticket, process, wfl_hold(&ticket));
            served = true;
        }
        served = served || name[0] == '\0';
        if (process >= 0)
        {
            close(process);
        }
        if (file >= 0)
        {
            close(file);
        }
    }
    close(turns);
    return 0;
}

// ---------------------------------------------------------------------------
// Joining, and waiting for a hold
// ---------------------------------------------------------------------------

static void wfl_heard(int number)
{
    (void)number;
}

// Joins the line in `directory` for the comparison in `comparison`, which `self` times.
static WflLine wfl_join(const char* directory, const char* self, const char* comparison)
{
    WflLine line = { .directory = directory, .joined = wfb_now_ns() };
    if (mkdir(directory, 0700) != 0 && errno != EEXIST)
    {
        wfb_corpora_die("can't make %s: %s", directory, strerror(errno));
    }
    char* const paths[3] = { realpath(directory, NULL), realpath(self, NULL), realpath(comparison, NULL) };
    for (uint32_t i = 0u; i < 3u; i += 1u)
    {
        if (paths[i] == NULL || strpbrk(paths[i], "'\n") != NULL)
        {
            wfb_corpora_die("no path for the line: %s", i == 0u ? directory : i == 1u ? self : comparison);
        }
    }
    wfl_expect_private(paths[0]);
    line.directory = paths[0];
    line.self = paths[1];
    line.comparison = paths[2];
    line.name = wfb_text("%020llu-%ld.ticket", (unsigned long long)line.joined, (long)getpid());
    const char* const path = wfb_text("%s/%s", line.directory, line.name);
    const char* const unready = wfb_text("%s.new", path);
    line.ticket = open(unready, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    // One that comes late, for a hold that this controller has stopped waiting for, doesn't end it.
    const struct sigaction heard = { .sa_handler = wfl_heard, .sa_flags = SA_RESTART };
    if (line.ticket < 0 || sigaction(BUSTER_WFL_ENDED, &heard, NULL) != 0)
    {
        wfb_corpora_die("can't join the line in %s: %s", line.directory, strerror(errno));
    }
    // Locked before it has the name that others look for, or they would take it for a dead one's.
    wfl_lock(line.ticket, unready);
    if (rename(unready, path) != 0)
    {
        wfb_corpora_die("can't join the line in %s: %s", line.directory, strerror(errno));
    }
    // Others write its holds' output behind its own.
    for (int output = 1; output <= 2; output += 1)
    {
        const int flags = fcntl(output, F_GETFL);
        if (flags >= 0)
        {
            (void)fcntl(output, F_SETFL, flags | O_APPEND);
        }
    }
    return line;
}

// Asks for the machine, for whoever is first when it's granted. What exclusive.sh says meanwhile goes to line.log beside the comparison.
static pid_t wfl_request(const WflLine* line, const char* lock, const sigset_t* before)
{
    const pid_t child = fork();
    if (child == 0)
    {
        const int log = open(wfb_text("%s/line.log", line->comparison), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        if (log >= 0)
        {
            (void)dup2(log, 1);
            (void)dup2(log, 2);
        }
        (void)sigprocmask(SIG_SETMASK, before, NULL);
        if (!wfl_note_bounds())
        {
            _exit(BUSTER_WFL_NO_HOLD);
        }
        execl("/bin/sh", "sh", "-c", wfb_text("exec \"%s\" '%s' --line serve '%s'", lock, line->self, line->directory), (char*)NULL);
        _exit(127);
    }
    return child;
}

// What has become of the hold that a ticket asks for.
typedef enum WflHold
{
    WFL_WAITS,
    WFL_BEGUN, // and a server lives, this one's or another one's by now
    WFL_LOST,  // begun, and no server lives
} WflHold;

static WflHold wfl_look(const WflLine* line)
{
    WflTicket now;
    wfl_edit(line->ticket, true);
    const bool begun = wfl_read_ticket(line->ticket, &now) && now.waits == 0;
    wfl_edit(line->ticket, false);
    const int turns = begun ? open(wfb_text("%s/turns", line->directory), O_RDONLY | O_CLOEXEC | O_NOFOLLOW) : -1;
    const bool lives = turns >= 0 && flock(turns, LOCK_SH | LOCK_NB) != 0;
    if (turns >= 0)
    {
        close(turns);
    }
    return !begun ? WFL_WAITS : lives ? WFL_BEGUN : WFL_LOST;
}

// Whether the request at exclusive.sh has come back, and what was wrong with it.
static bool wfl_is_back(WflLine* line, int* failed)
{
    int ended = 0;
    const bool back = line->request > 0 && waitpid(line->request, &ended, WNOHANG) == line->request;
    if (back)
    {
        line->request = 0;
        *failed = !WIFEXITED(ended) ? 128 + WTERMSIG(ended) : WEXITSTATUS(ended);
    }
    return back;
}

static void wfl_ask(const WflLine* line, const WflTicket* ticket)
{
    wfl_edit(line->ticket, true);
    wfl_write_ticket(line->ticket, ticket);
    wfl_edit(line->ticket, false);
}

// Waits until a hold of this comparison has ended, which has about `left` seconds of the machine to go, and gives the hold's status. Or that
// of a request that failed before any hold of its began: then there is no machine to wait for.
static int wfl_turn(WflLine* line, const char* lock, const char* option, double left)
{
    fflush(NULL);
    sigset_t signals;
    sigset_t before;
    sigset_t ends;
    (void)sigemptyset(&ends);
    (void)sigaddset(&ends, BUSTER_WFL_ENDED);
    signals = ends;
    (void)sigaddset(&signals, SIGCHLD);
    (void)sigprocmask(SIG_BLOCK, &signals, &before);
    line->turn += 1u;
    WflTicket ticket = { .joined = line->joined, .asked = wfb_now_ns(), .left = left, .waits = 1, .controller = (long)getpid(), .turn = line->turn };
    if (snprintf(ticket.hold, sizeof(ticket.hold), "exec '%s' %s hold '%s'", line->self, option, line->comparison) >= (int)sizeof(ticket.hold))
    {
        wfb_corpora_die("no room for %s in a ticket", line->comparison);
    }
    wfl_ask(line, &ticket);
    int status = -1;
    while (status < 0)
    {
        int failed = 0;
        if (line->request <= 0)
        {
            line->request = wfl_request(line, lock, &before);
            failed = line->request < 0 ? 1 : 0;
        }
        siginfo_t heard = { 0 };
        const struct timespec now = { 0 };
        // One that came back while the controller did something else has no signal any more.
        bool back = wfl_is_back(line, &failed);
        int signal = 0;
        if (!back && failed == 0)
        {
            const struct timespec soon = { .tv_sec = BUSTER_WFL_LOOK_S };
            signal = sigtimedwait(&signals, &heard, &soon);
            back = wfl_is_back(line, &failed);
        }
        // A server says that a hold has ended before it ends itself. So if none lives, whatever there is to hear has been said.
        const WflHold hold = wfl_look(line);
        signal = signal != BUSTER_WFL_ENDED ? sigtimedwait(&ends, &heard, &now) : signal;
        while (signal == BUSTER_WFL_ENDED && status < 0)
        {
            // Another turn's comes late, when its request had failed meanwhile. It says nothing about this one.
            status = heard.si_value.sival_int >> 8 == wfl_says(line->turn, 0) >> 8 ? heard.si_value.sival_int & 255 : -1;
            signal = status < 0 ? sigtimedwait(&ends, &heard, &now) : 0;
        }
        if (status < 0 && failed != 0)
        {
            // No machine for this request. If another one has begun the hold, its end is still to come.
            status = hold == WFL_BEGUN ? -1 : failed;
            wfl_nap(status < 0 ? 1000u : 0u);
        }
        else if (status < 0 && hold == WFL_LOST)
        {
            wfl_ask(line, &ticket);
        }
    }
    ticket.waits = 0;
    wfl_ask(line, &ticket);
    (void)sigprocmask(SIG_SETMASK, &before, NULL);
    return status;
}

static void wfl_leave(const WflLine* line)
{
    (void)unlink(wfb_text("%s/%s", line->directory, line->name));
    close(line->ticket);
}

static int wfl_main(int count, char** arguments)
{
    int result = 2;
    if (count == 2 && strcmp(arguments[0], "serve") == 0)
    {
        result = wfl_serve(arguments[1]);
    }
    else
    {
        fputs("usage: wf_bench --line serve DIRECTORY (a request at exclusive.sh runs it)\n", stderr);
    }
    return result;
}

// ---------------------------------------------------------------------------
// The self-test
// ---------------------------------------------------------------------------

// A ticket as if its controller had joined at `joined`. Each has an open file of its own, whose lock says that it lives.
static WflLine wfl_test_ticket(const char* directory, uint64_t joined, double left, bool waits)
{
    WflLine line = wfl_join(directory, "/proc/self/exe", directory);
    line.joined = joined;
    const WflTicket ticket = { .joined = joined, .asked = joined, .left = left, .waits = waits ? 1 : 0, .controller = (long)getpid(), .hold = "exit 5" };
    wfl_write_ticket(line.ticket, &ticket);
    return line;
}

static bool wfl_test_first(const char* directory, unsigned long long turn, const WflLine* line)
{
    WflTicket ticket = { 0 };
    return strcmp(wfl_first(directory, turn, &ticket), line != NULL ? line->name : "") == 0 && (line == NULL || (ticket.joined == line->joined && strcmp(ticket.hold, "exit 5") == 0));
}

static bool wfl_test_order(const char* directory)
{
    WflLine lines[5];
    lines[0] = wfl_test_ticket(directory, 10u, 6000.0, true);
    lines[1] = wfl_test_ticket(directory, 20u, 42.0, true);
    lines[2] = wfl_test_ticket(directory, 30u, 90.0, true);
    lines[3] = wfl_test_ticket(directory, 40u, 42.0, true);
    lines[4] = wfl_test_ticket(directory, 5u, 1.0, false); // has a hold or pauses
    bool ok = true;
    for (unsigned long long turn = 0u; turn < 2u * BUSTER_WFL_OLDEST; turn += 1u)
    {
        ok = ok && wfl_test_first(directory, turn, &lines[turn % BUSTER_WFL_OLDEST == 3u ? 0u : 1u]);
    }
    // One whose process has ended is passed over, and its ticket goes. One that nobody can read is only passed over.
    const char* const dead = wfb_text("%s/%s", directory, lines[1].name);
    close(lines[1].ticket);
    ok = ok && wfl_test_first(directory, 0u, &lines[3]) && access(dead, F_OK) != 0;
    ok = ok && ftruncate(lines[3].ticket, 60) == 0 && wfl_test_first(directory, 0u, &lines[2]);
    ok = ok && access(wfb_text("%s/%s", directory, lines[3].name), F_OK) == 0;
    // Longer to go than before: it isn't first any more. The oldest has its turns until it's finished, and then the next one is the oldest.
    WflTicket ticket = { .joined = 30u, .left = 7000.0, .waits = 1, .hold = "exit 5" };
    wfl_write_ticket(lines[2].ticket, &ticket);
    const WflLine young = wfl_test_ticket(directory, 50u, 8000.0, true);
    ok = ok && wfl_test_first(directory, 0u, &lines[0]) && wfl_test_first(directory, 3u, &lines[0]) && wfl_test_first(directory, 7u, &lines[0]);
    ticket.joined = 10u;
    ticket.waits = 0;
    wfl_write_ticket(lines[0].ticket, &ticket);
    ok = ok && wfl_test_first(directory, 3u, &lines[2]);
    wfl_leave(&young);
    ok = ok && fcntl(lines[0].ticket, F_GETFD) == FD_CLOEXEC;
    // A hold begins once, and only the one that was chosen: not that of another turn, and not if its controller is gone.
    WflTicket chosen = { 0 };
    const char* const name = wfl_first(directory, 3u, &chosen);
    const int file = open(wfb_text("%s/%s", directory, name), O_RDWR | O_CLOEXEC);
    int processes[4] = { -1, -1, -1, -1 };
    WflTicket other = chosen;
    other.turn += 1u;
    other.controller = (long)getpid();
    chosen.controller = other.controller;
    ok = ok && file >= 0 && !wfl_begin(file, &other, &processes[0]) && wfl_begin(file, &chosen, &processes[1]) && !wfl_begin(file, &chosen, &processes[2]);
    wfl_write_ticket(lines[2].ticket, &chosen);
    (void)flock(lines[2].ticket, LOCK_UN);
    ok = ok && !wfl_begin(file, &chosen, &processes[3]);
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        close(processes[i]);
    }
    close(file);
    for (uint32_t i = 0u; i < 5u; i += 1u)
    {
        if (i != 1u)
        {
            wfl_leave(&lines[i]);
        }
    }
    return ok && wfl_test_first(directory, 0u, NULL);
}

// A trial of the line: a directory with the line, a lock that stands for exclusive.sh, and the log of the holds in their order.
typedef struct WflTrial WflTrial;
struct WflTrial
{
    const char* directory;
    const char* lock;
    int machine; // the lock's file
};

static bool wfl_test_script(const char* path, const char* text)
{
    FILE* const file = fopen(path, "w");
    const bool ok = file != NULL && fputs(text, file) >= 0;
    return file != NULL && fclose(file) == 0 && ok && chmod(path, 0755) == 0;
}

// Makes a trial, whose machine this process has until it gives it back.
static bool wfl_test_trial(const char* directory, WflTrial* trial)
{
    trial->directory = directory;
    trial->lock = wfb_text("%s/exclusive", directory);
    bool ok = mkdir(directory, 0700) == 0 && wfl_test_script(trial->lock, wfb_text("#!/bin/sh\nexec 9>> '%s/machine'\nflock 9\n\"$@\"\n", directory));
    trial->machine = open(wfb_text("%s/machine", directory), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    ok = ok && trial->machine >= 0;
    if (ok)
    {
        wfl_lock(trial->machine, "the trial's machine");
    }
    return ok;
}

// Its controllers have the file too by now, so closing it here wouldn't give the lock back.
static void wfl_test_free(const WflTrial* trial)
{
    if (trial->machine >= 0)
    {
        (void)flock(trial->machine, LOCK_UN);
        close(trial->machine);
    }
}

// Starts a controller with `turns` holds of ten seconds to go, as it says. Its holds write its letter into the log and then do `also`. It takes
// status 7 for its second hold if it's `b`, and 0 for all others. If it's `l`, it comes back later than a server waits. After a status that no
// hold gives it tries again. Gives it once it waits.
static pid_t wfl_test_controller(const WflTrial* trial, char letter, unsigned turns, const char* also)
{
    const char* const comparison = wfb_text("%s/%c", trial->directory, letter);
    const char* const self = wfb_text("%s/wf_bench", comparison);
    char program[4096] = "";
    bool ok = readlink("/proc/self/exe", program, sizeof(program) - 1u) > 0 && mkdir(comparison, 0700) == 0;
    ok = ok && wfl_test_script(self, wfb_text("#!/bin/sh\nif [ \"$1\" = --line ]; then exec '%s' \"$@\"; fi\ntest \"$*\" = \"--test key hold %s\" && mkdir '%s/busy' || exit 9\n"
                                              "printf '%c' >> '%s/log'\necho 'hold of %c'\nsleep 0.01\nrmdir '%s/busy'\n%s\n",
                                              program, comparison, trial->directory, letter, trial->directory, letter, trial->directory, also));
    fflush(NULL);
    const pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        (void)prctl(PR_SET_PDEATHSIG, SIGKILL);
        const int log = open(wfb_text("%s/run.log", comparison), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        ok = log >= 0 && dup2(log, 1) == 1;
        WflLine line = wfl_join(wfb_text("%s/line", trial->directory), self, comparison);
        unsigned tries = 0u;
        for (unsigned turn = 0u; ok && turn < turns; tries += 1u)
        {
            const int status = wfl_turn(&line, trial->lock, "--test key", 10.0 * (turns - turn));
            const bool expected = status == (letter == 'b' && turn == 1u ? 7 : 0);
            printf("turn %u\n", turn);
            wfl_nap(letter == 'l' ? BUSTER_WFL_AGAIN_MS + 200u : 20u); // as if it read its samples
            ok = (expected || status > 128) && tries < 100u;
            turn += expected ? 1u : 0u;
        }
        fflush(NULL);
        wfl_leave(&line);
        _exit(ok ? 0 : 1);
    }
    return child;
}

// How many of the tickets say that their controllers wait, or with ALL how many there are.
static uint32_t wfl_test_count(const WflTrial* trial, bool all)
{
    uint32_t count = 0u;
    DIR* const tickets = opendir(wfb_text("%s/line", trial->directory));
    for (struct dirent* entry = tickets != NULL ? readdir(tickets) : NULL; entry != NULL; entry = readdir(tickets))
    {
        const bool named = strstr(entry->d_name, ".ticket") != NULL;
        const int file = named ? openat(dirfd(tickets), entry->d_name, O_RDONLY | O_CLOEXEC) : -1;
        WflTicket ticket;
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

static bool wfl_test_waiting(const WflTrial* trial, uint32_t count)
{
    unsigned tries = 0u;
    while (tries < 1000u && wfl_test_count(trial, false) != count)
    {
        wfl_nap(5u);
        tries += 1u;
    }
    return tries < 1000u;
}

static bool wfl_test_ends(pid_t controller)
{
    int status = 0;
    return controller > 0 && waitpid(controller, &status, 0) == controller && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static const char* wfl_test_log(const WflTrial* trial)
{
    return wfb_corpora_ask(wfb_text("cat '%s/log'", trial->directory));
}

// Three controllers with 6, 2 and 3 holds to go, all in line before the machine is free. The shortest is first, and the one that came first
// has every fourth turn, whoever's request is granted. Each hears its own holds' statuses, and its log has the holds' output between its own.
static bool wfl_test_turns(const char* directory)
{
    WflTrial trial;
    bool ok = wfl_test_trial(directory, &trial);
    static const unsigned turns[3] = { 6u, 2u, 3u };
    pid_t children[3] = { 0 };
    for (uint32_t i = 0u; ok && i < 3u; i += 1u)
    {
        children[i] = wfl_test_controller(&trial, (char)('a' + (int)i), turns[i], i == 1u ? wfb_text("test \"$(tr -dc b < '%s/log')\" != bb || exit 7", directory) : "");
        ok = wfl_test_waiting(&trial, i + 1u);
    }
    wfl_test_free(&trial);
    for (uint32_t i = 0u; i < 3u; i += 1u)
    {
        ok = wfl_test_ends(children[i]) && ok;
    }
    ok = ok && strcmp(wfl_test_log(&trial), "bbcaccaaaaa") == 0 && wfl_test_count(&trial, true) == 0u;
    for (uint32_t i = 0u; ok && i < 3u; i += 1u)
    {
        const char letter = (char)('a' + (int)i);
        ok = system(wfb_text("awk 'NR %% 3 == 1 && /^line: its turn after [0-9.]+ s, with about [0-9]+ s to go, by the request of [a-z]+$/ || NR %% 3 == 2 && $0 == \"hold of %c\" || NR %% 3 == 0 && $0 == \"turn \" NR / 3 - 1 { n += 1 } END { exit n != %u || NR != n }' '%s/%c/run.log'",
                             letter, 3u * turns[i], directory, letter)) == 0;
    }
    return ok;
}

// One is stopped while it waits, and would be first. It gets one hold, and the other one all of its own. Then it goes on and has its second.
static bool wfl_test_stopped(const char* directory)
{
    WflTrial trial;
    bool ok = wfl_test_trial(directory, &trial);
    const pid_t other = ok ? wfl_test_controller(&trial, 'o', 6u, "") : -1;
    ok = ok && wfl_test_waiting(&trial, 1u);
    const pid_t stopped = ok ? wfl_test_controller(&trial, 's', 2u, "") : -1;
    ok = ok && wfl_test_waiting(&trial, 2u) && kill(stopped, SIGSTOP) == 0;
    wfl_test_free(&trial);
    ok = wfl_test_ends(other) && ok;
    ok = ok && strcmp(wfl_test_log(&trial), "soooooo") == 0;
    if (stopped > 0)
    {
        (void)kill(stopped, SIGCONT);
    }
    ok = wfl_test_ends(stopped) && ok;
    return ok && strcmp(wfl_test_log(&trial), "soooooos") == 0 && wfl_test_count(&trial, true) == 0u;
}

// The first hold ends the process that serves it, which so never says that the hold has ended. That was the request of the other one, since
// this one's comes to the lock a moment later. So one hears of a request that failed, and the other one finds out when its own comes back.
static bool wfl_test_killed(const char* directory)
{
    WflTrial trial;
    bool ok = wfl_test_trial(directory, &trial);
    const pid_t server = ok ? wfl_test_controller(&trial, 'x', 3u, "") : -1;
    ok = ok && wfl_test_waiting(&trial, 1u);
    WflTrial late = trial;
    late.lock = wfb_text("%s/late", directory);
    ok = ok && wfl_test_script(late.lock, wfb_text("#!/bin/sh\nsleep 0.3\nexec '%s' \"$@\"\n", trial.lock));
    const pid_t served = ok ? wfl_test_controller(&late, 'y', 2u, wfb_text("! mkdir '%s/killed' 2> /dev/null || kill -KILL $PPID", directory)) : -1;
    ok = ok && wfl_test_waiting(&trial, 2u);
    wfl_test_free(&trial);
    ok = wfl_test_ends(server) && ok;
    ok = wfl_test_ends(served) && ok;
    // The hold whose end nobody heard of counts for nothing, so there is one more of them.
    const char* const log = wfl_test_log(&trial);
    ok = ok && log[0] == 'y' && strlen(log) == 6u && wfl_test_count(&trial, true) == 0u;
    ok = ok && system(wfb_text("grep -q '^turn 1$' '%s/x/run.log' && test \"$(grep -c '^turn 0$' '%s/x/run.log')\" = 2 && test \"$(grep -c '^turn 0$' '%s/y/run.log')\" = 1", directory, directory, directory)) == 0;
    return ok;
}

// The end of another turn's hold comes while a controller waits, and it goes on waiting.
static bool wfl_test_late(const char* directory)
{
    WflTrial trial;
    bool ok = wfl_test_trial(directory, &trial);
    const pid_t controller = ok ? wfl_test_controller(&trial, 'q', 2u, "") : -1;
    ok = ok && wfl_test_waiting(&trial, 1u) && sigqueue(controller, BUSTER_WFL_ENDED, (union sigval){ .sival_int = wfl_says(2u, 0) }) == 0;
    wfl_nap(100u);
    ok = ok && wfl_test_count(&trial, false) == 1u && access(wfb_text("%s/log", directory), F_OK) != 0;
    wfl_test_free(&trial);
    ok = wfl_test_ends(controller) && ok;
    return ok && strcmp(wfl_test_log(&trial), "qq") == 0;
}

// One takes longer to come back than a server waits, so that its own request comes back in between, which it doesn't hear.
static bool wfl_test_slow(const char* directory)
{
    WflTrial trial;
    bool ok = wfl_test_trial(directory, &trial);
    const pid_t controller = ok ? wfl_test_controller(&trial, 'l', 2u, "") : -1;
    wfl_test_free(&trial);
    ok = wfl_test_ends(controller) && ok;
    return ok && strcmp(wfl_test_log(&trial), "ll") == 0;
}

// One finishes by the other one's request, and its directory is deleted while its own still waits. Nothing of it comes back.
static bool wfl_test_cleaned(const char* directory)
{
    WflTrial trial;
    bool ok = wfl_test_trial(directory, &trial);
    const pid_t other = ok ? wfl_test_controller(&trial, 'd', 3u, "") : -1;
    ok = ok && wfl_test_waiting(&trial, 1u);
    WflTrial late = trial;
    late.lock = wfb_text("%s/late", directory);
    ok = ok && wfl_test_script(late.lock, wfb_text("#!/bin/sh\nsleep 0.3\nexec '%s' \"$@\"\n", trial.lock));
    const pid_t finished = ok ? wfl_test_controller(&late, 'c', 1u, "") : -1;
    ok = ok && wfl_test_waiting(&trial, 2u);
    wfl_test_free(&trial);
    ok = wfl_test_ends(finished) && ok;
    ok = ok && system(wfb_text("rm -r '%s/c'", directory)) == 0;
    ok = wfl_test_ends(other) && ok;
    wfl_nap(500u);
    return ok && strcmp(wfl_test_log(&trial), "cddd") == 0 && access(wfb_text("%s/c", directory), F_OK) != 0 && wfl_test_count(&trial, true) == 0u;
}

// Starts what waits for the trial's machine as a job of CI does, and writes `C` into the log once it has it.
static pid_t wfl_test_ci_job(const WflTrial* trial)
{
    const char* const machine = wfb_text("%s/machine", trial->directory);
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        (void)prctl(PR_SET_PDEATHSIG, SIGKILL);
        execlp("flock", "flock", machine, "sh", "-c", wfb_text("printf C >> '%s/log'; sleep 0.05", trial->directory), (char*)NULL);
        _exit(127);
    }
    return child;
}

static bool wfl_test_ci_waits(bool waits)
{
    unsigned tries = 0u;
    while (tries < 1000u && wfl_ci_waits() != waits)
    {
        wfl_nap(5u);
        tries += 1u;
    }
    return tries < 1000u;
}

// Two jobs of CI ask last, and both have the machine before the first hold. A job for another lock doesn't count, and what goes to one of CI
// is no turn of the line.
static bool wfl_test_ci(const char* directory)
{
    WflTrial trial;
    bool ok = wfl_test_trial(directory, &trial) && setenv(BUSTER_WFL_CI_LOCK, wfb_text("%s/machine", directory), 1) == 0;
    WflTrial other;
    ok = ok && wfl_test_trial(wfb_text("%s/other", directory), &other);
    const pid_t stranger = ok ? wfl_test_ci_job(&other) : -1;
    wfl_nap(100u);
    ok = ok && !wfl_ci_waits() && access(wfb_text("%s/other/log", directory), F_OK) != 0;
    if (stranger > 0)
    {
        wfl_test_free(&other);
    }
    ok = wfl_test_ends(stranger) && ok;
    pid_t children[4] = { -1, -1, -1, -1 };
    children[0] = ok ? wfl_test_controller(&trial, 'g', 2u, "") : -1;
    ok = ok && wfl_test_waiting(&trial, 1u);
    children[1] = ok ? wfl_test_controller(&trial, 'h', 1u, "") : -1;
    ok = ok && wfl_test_waiting(&trial, 2u) && !wfl_ci_waits();
    children[2] = ok ? wfl_test_ci_job(&trial) : -1;
    children[3] = ok ? wfl_test_ci_job(&trial) : -1;
    ok = ok && wfl_test_ci_waits(true);
    wfl_nap(100u); // so that the second one waits, too
    wfl_test_free(&trial);
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        ok = wfl_test_ends(children[i]) && ok;
    }
    ok = ok && strcmp(wfl_test_log(&trial), "CChgg") == 0 && !wfl_ci_waits() && strtoul(wfb_corpora_ask(wfb_text("cat '%s/line/turns'", directory)), NULL, 10) == 3u;
    return ok && unsetenv(BUSTER_WFL_CI_LOCK) == 0;
}

// A job of CI that is stopped while it waits never takes the machine. The holds come after all, each after so many requests that gave it back.
static bool wfl_test_stuck(const char* directory)
{
    WflTrial trial;
    bool ok = wfl_test_trial(directory, &trial) && setenv(BUSTER_WFL_CI_LOCK, wfb_text("%s/machine", directory), 1) == 0;
    const pid_t job = ok ? wfl_test_ci_job(&trial) : -1;
    ok = ok && wfl_test_ci_waits(true) && kill(job, SIGSTOP) == 0;
    const pid_t controller = ok ? wfl_test_controller(&trial, 'k', 2u, "") : -1;
    ok = ok && wfl_test_waiting(&trial, 1u);
    wfl_test_free(&trial);
    ok = wfl_test_ends(controller) && ok;
    ok = ok && strcmp(wfl_test_log(&trial), "kk") == 0;
    ok = ok && strtoul(wfb_corpora_ask(wfb_text("grep -c 'a job of CI waits' '%s/k/line.log'", directory)), NULL, 10) == 2u * BUSTER_WFL_GIVES;
    if (job > 0)
    {
        (void)kill(job, SIGCONT);
    }
    ok = wfl_test_ends(job) && ok;
    return ok && unsetenv(BUSTER_WFL_CI_LOCK) == 0;
}

// Whether a process that adopts OTHER's circumstances, after `changes` as exclusive.sh might make them, passes the shell's `test`.
static bool wfl_test_adopted(pid_t other, bool changes, const char* test)
{
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        const struct rlimit files = { 55u, 78u };
        bool ok = wfl_note_bounds() && setenv("BUSTER_9700X_HELD", "1", 1) == 0 && setenv("BUSTER_WFL_TEST", "mine", 1) == 0;
        ok = ok && (!changes || (setrlimit(RLIMIT_NOFILE, &files) == 0 && setpriority(PRIO_PROCESS, 0, 3) == 0));
        char** const environment = ok ? wfl_adopt((long)other) : NULL;
        if (environment != NULL)
        {
            execle("/bin/sh", "sh", "-c", test, (char*)NULL, environment);
        }
        _exit(BUSTER_WFL_NO_HOLD);
    }
    int status = 0;
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == (test != NULL ? 0 : BUSTER_WFL_NO_HOLD);
}

// A process that takes over another one's circumstances has its environment, directory, CPUs, limits and priority, and none of its own. But
// what exclusive.sh has set stays: its variables, and here a limit and the priority.
static bool wfl_test_adopt(const char* directory)
{
    bool ok = mkdir(directory, 0700) == 0;
    fflush(NULL);
    const pid_t other = ok ? fork() : -1;
    if (other == 0)
    {
        (void)prctl(PR_SET_PDEATHSIG, SIGKILL);
        cpu_set_t cpus;
        CPU_ZERO(&cpus);
        const bool ready = sched_getaffinity(0, sizeof(cpus), &cpus) == 0;
        int last = CPU_SETSIZE - 1;
        while (last > 0 && !CPU_ISSET(last, &cpus))
        {
            last -= 1;
        }
        CPU_ZERO(&cpus);
        CPU_SET(last, &cpus);
        const struct rlimit files = { 77u, 78u };
        if (ready && chdir(directory) == 0 && sched_setaffinity(0, sizeof(cpus), &cpus) == 0 && setrlimit(RLIMIT_NOFILE, &files) == 0 && setpriority(PRIO_PROCESS, 0, 5) == 0)
        {
            execle("/bin/sh", "sh", "-c", "echo > ready; exec sleep 60", (char*)NULL, (char* const[]){ (char[]){ "PATH=/usr/bin:/bin" }, (char[]){ "ITS=own" }, (char[]){ "BUSTER_9700X_HELD=its" }, NULL });
        }
        _exit(1);
    }
    for (unsigned tries = 0u; tries < 1000u && access(wfb_text("%s/ready", directory), F_OK) != 0; tries += 1u)
    {
        wfl_nap(5u);
    }
    static const char all[] = "test \"$ITS$BUSTER_9700X_HELD$BUSTER_WFL_TEST\" = own1 && test -e ready && test \"$(ulimit -Sn) $(ulimit -Hn) $(nice) $(nproc)\" = ";
    ok = ok && wfl_test_adopted(other, false, wfb_text("%s'77 78 5 1'", all)) && wfl_test_adopted(other, true, wfb_text("%s'55 78 3 1'", all));
    // One that is gone has none, so its hold doesn't start.
    if (other > 0)
    {
        (void)kill(other, SIGKILL);
        (void)waitpid(other, NULL, 0);
    }
    return ok && wfl_test_adopted(other, false, NULL);
}

// A controller whose output nobody else can open: its hold doesn't start, and that is a failed one. No other one hears of it.
static bool wfl_test_mute(const char* directory)
{
    WflTrial trial;
    bool ok = wfl_test_trial(directory, &trial);
    const char* const comparison = wfb_text("%s/m", directory);
    char program[4096] = "";
    ok = ok && readlink("/proc/self/exe", program, sizeof(program) - 1u) > 0 && mkdir(comparison, 0700) == 0;
    ok = ok && wfl_test_script(wfb_text("%s/wf_bench", comparison), wfb_text("#!/bin/sh\nif [ \"$1\" = --line ]; then exec '%s' \"$@\"; fi\nprintf m >> '%s/log'\n", program, directory));
    int ends[2] = { -1, -1 };
    ok = ok && socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) == 0;
    wfl_test_free(&trial);
    fflush(NULL);
    const pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        (void)prctl(PR_SET_PDEATHSIG, SIGKILL);
        const bool mute = dup2(ends[0], 1) == 1;
        WflLine line = wfl_join(wfb_text("%s/line", directory), wfb_text("%s/wf_bench", comparison), comparison);
        const int status = wfl_turn(&line, trial.lock, "--test", 10.0);
        wfl_leave(&line);
        _exit(mute && status == BUSTER_WFL_NO_HOLD ? 0 : 1);
    }
    ok = wfl_test_ends(child) && ok;
    close(ends[0]);
    close(ends[1]);
    return ok && access(wfb_text("%s/log", directory), F_OK) != 0 && system(wfb_text("grep -q \"can't have its output\" '%s/line.log'", comparison)) == 0;
}

// Without exclusive.sh there is no machine to wait for. And a line that others could write to isn't served.
static bool wfl_test_nothing(const char* directory)
{
    WflLine line = wfl_join(directory, "/proc/self/exe", directory);
    const int status = wfl_turn(&line, wfb_text("%s/nothing", directory), "--test", 10.0);
    bool ok = status == 127 && line.request == 0 && wfl_test_first(directory, 0u, NULL);
    wfl_leave(&line);
    fflush(NULL);
    const pid_t child = ok && chmod(directory, 0770) == 0 ? fork() : -1;
    if (child == 0)
    {
        (void)wfb_silence_stderr();
        (void)wfl_serve(directory);
        _exit(0);
    }
    int ended = 0;
    ok = ok && child > 0 && waitpid(child, &ended, 0) == child && WIFEXITED(ended) && WEXITSTATUS(ended) == 1;
    return ok;
}

static bool wfl_test(const char* work)
{
    // A line that keeps somebody for ever ends the self-test, which takes seconds here.
    (void)alarm(60u);
    static bool (*const tests[])(const char*) = { wfl_test_order, wfl_test_turns, wfl_test_stopped, wfl_test_killed, wfl_test_late, wfl_test_slow, wfl_test_cleaned, wfl_test_adopt, wfl_test_mute, wfl_test_nothing, wfl_test_ci, wfl_test_stuck };
    bool ok = true;
    for (size_t i = 0u; i < sizeof(tests) / sizeof(tests[0]); i += 1u)
    {
        const bool passed = tests[i](wfb_text("%s/line-%zu", work, i));
        if (!passed)
        {
            fprintf(stderr, "wf_bench --self-test FAIL: the line for the 9700X, part %zu\n", i);
        }
        ok = ok && passed;
    }
    (void)alarm(0u);
    return ok;
}
