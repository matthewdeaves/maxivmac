/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Part of maxivmac (GPL v2, see LICENSE).
 *
 * ethhub tests.  Run: ethhub-tests [name-part]  (ctest -R ethhub)
 *
 * The hub is compiled into this program and each test runs it in a child
 * process, so that the sanitizers and the mutation run see the hub's code.
 */
/* first: the hub says which parts of POSIX the system headers must give */
#ifdef __APPLE__
#define _DARWIN_C_SOURCE /* MSG_DONTWAIT */
#endif
#define main ethhub_main
#include "../ethhub.c" // NOLINT(bugprone-suspicious-include)
#undef main

#include <setjmp.h>
#include <stdarg.h>
#include <sys/resource.h>
#include <sys/wait.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

/* ---- failures --------------------------------------------------------- */

static jmp_buf t_abort; /* out of the failed test */
static int t_failed;

#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            printf("  %s:%d: not true: %s\n", __FILE__, __LINE__, #cond); \
            longjmp(t_abort, 1);                                         \
        }                                                                \
    } while (0)

#define CHECK_EQ(a, b)                                                              \
    do {                                                                            \
        long long x_ = (long long)(a), y_ = (long long)(b);                         \
        if (x_ != y_) {                                                             \
            printf("  %s:%d: %s is %lld, wanted %lld\n", __FILE__, __LINE__, #a, x_, y_); \
            longjmp(t_abort, 1);                                                    \
        }                                                                           \
    } while (0)

static double t_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void t_sleep(double s)
{
    struct timespec ts = {(time_t)s, (long)((s - (double)(time_t)s) * 1e9)};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

/* ---- the files of one test -------------------------------------------- */

static char t_dir[64];
static char t_paths[32][128];
static int t_npaths;

static const char *t_path(const char *name)
{
    CHECK(t_npaths < 32);
    char *p = t_paths[t_npaths++];
    snprintf(p, sizeof t_paths[0], "%s/%s%d", t_dir, name, t_npaths);
    return p;
}

static void t_write(const char *path, const void *data, size_t n)
{
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    CHECK(fwrite(data, 1, n, f) == n);
    CHECK(fclose(f) == 0);
}

/* The whole file, NUL-terminated, in one static buffer. */
static const char *t_read(const char *path, size_t *len)
{
    static char text[1 << 20];
    size_t n = 0;
    FILE *f = fopen(path, "rb");
    if (f) {
        n = fread(text, 1, sizeof text - 1, f);
        fclose(f);
    }
    text[n] = 0;
    if (len)
        *len = n;
    return text;
}

static const char *t_key(const void *key, size_t n, int mode)
{
    const char *p = t_path("key");
    t_write(p, key, n);
    CHECK(chmod(p, (mode_t)mode) == 0);
    return p;
}

#define KEY "correct horse battery staple"
#define KEYFILE() t_key(KEY, strlen(KEY), 0600)

/* ---- hubs ------------------------------------------------------------- */

typedef struct {
    pid_t pid; /* 0: the slot is free */
    struct sockaddr_in addr;
    int out;          /* its stdout */
    int errpipe;      /* its stderr, when that may not be a file; else -1 */
    const char *err;  /* its stderr file */
    const char *clock; /* the clock file, or NULL */
    long now;
    int status; /* when it has ended */
    bool ended;
} THub;

static THub t_hubs[4];
static int t_socks[64];
static int t_nsocks;

typedef struct {
    bool clock;       /* time passes only when t_advance() says so */
    const char *listen;
    bool small_disk;  /* files may grow to 100 bytes, then writes fail */
} THow;

static void t_write_clock(const THub *h)
{
    char tmp[160], text[32];
    snprintf(tmp, sizeof tmp, "%s.new", h->clock);
    int n = snprintf(text, sizeof text, "%ld", h->now);
    t_write(tmp, text, (size_t)n);
    CHECK(rename(tmp, h->clock) == 0);
}

/* Becomes the hub: never returns. */
static void t_exec_hub(const THow *how, const char *const *args, const char *clock)
{
    static char *argv[64];
    static char store[64][300];
    int argc = 0;
#ifdef __linux__
    prctl(PR_SET_PDEATHSIG, SIGKILL); /* no hub outlives the test program */
#endif
    for (int i = 0; i < t_nsocks; i++)
        close(t_socks[i]);
    snprintf(store[0], sizeof store[0], "ethhub");
    argc = 1;
    if (how->listen) {
        snprintf(store[argc++], sizeof store[0], "--listen");
        snprintf(store[argc++], sizeof store[0], "%s", how->listen);
    }
    for (int i = 0; args[i] && argc < 63; i++)
        snprintf(store[argc++], sizeof store[0], "%s", args[i]);
    for (int i = 0; i < argc; i++)
        argv[i] = store[i];
    if (clock)
        setenv("ETHHUB_TEST_CLOCK", clock, 1);
    else
        unsetenv("ETHHUB_TEST_CLOCK");
    if (how->small_disk) {
        struct rlimit rl = {100, 100};
        signal(SIGXFSZ, SIG_IGN);
        setrlimit(RLIMIT_FSIZE, &rl);
    }
    exit(ethhub_main(argc, argv));
}

/* Reads one line from fd within `secs`; false at end of file or too late. */
static bool t_read_line(int fd, char *line, size_t cap, double secs)
{
    size_t n = 0;
    double until = t_now() + secs;
    while (n + 1 < cap) {
        struct pollfd p = {fd, POLLIN, 0};
        int ms = (int)((until - t_now()) * 1000);
        if (ms <= 0 || poll(&p, 1, ms) <= 0)
            break;
        if (read(fd, line + n, 1) != 1)
            break;
        if (line[n++] == '\n') {
            line[n] = 0;
            return true;
        }
    }
    line[n] = 0;
    return false;
}

static pid_t t_spawn(const THow *how, const char *const *args, const char *clock, const char *errfile,
                     int *out, int *errpipe)
{
    int o[2], e[2] = {-1, -1};
    CHECK(pipe(o) == 0);
    if (errpipe)
        CHECK(pipe(e) == 0);
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        dup2(o[1], 1);
        close(o[0]);
        close(o[1]);
        if (errpipe) {
            dup2(e[1], 2);
            close(e[0]);
            close(e[1]);
        } else {
            int fd = open(errfile, O_WRONLY | O_CREAT | O_APPEND, 0600);
            if (fd < 0)
                _exit(126);
            dup2(fd, 2);
            close(fd);
        }
        t_exec_hub(how, args, clock);
    }
    close(o[1]);
    *out = o[0];
    if (errpipe) {
        close(e[1]);
        *errpipe = e[0];
    }
    return pid;
}

static THub *t_start_how(THow how, const char *const *args)
{
    THub *h = NULL;
    for (int i = 0; i < 4 && !h; i++)
        if (!t_hubs[i].pid)
            h = &t_hubs[i];
    CHECK(h != NULL);
    memset(h, 0, sizeof *h);
    h->errpipe = -1;
    h->err = t_path("err");
    t_write(h->err, "", 0);
    if (how.clock) {
        h->clock = t_path("clock");
        h->now = 1000;
        t_write_clock(h);
    }
    if (!how.listen)
        how.listen = "127.0.0.1:0";
    h->pid = t_spawn(&how, args, h->clock, h->err, &h->out, how.small_disk ? &h->errpipe : NULL);
    char line[128];
    static const char said[] = "ethhub listening on ";
    CHECK(t_read_line(h->out, line, sizeof line, 20));
    CHECK(strncmp(line, said, sizeof said - 1) == 0);
    unsigned long port = strtoul(line + sizeof said - 1, NULL, 10);
    CHECK(port > 0 && port <= 65535);
    h->addr.sin_family = AF_INET;
    h->addr.sin_addr.s_addr = htonl(0x7F000001u);
    h->addr.sin_port = htons((uint16_t)port);
    return h;
}

#define ARGS(...) ((const char *const[]){__VA_ARGS__, NULL})
#define START(...) t_start_how((THow){0}, ARGS(__VA_ARGS__))
#define START_CLOCKED(...) t_start_how((THow){.clock = true}, ARGS(__VA_ARGS__))

/* Its exit status, within `secs`; -1 if it is still running. */
static int t_wait(pid_t pid, double secs)
{
    double until = t_now() + secs;
    for (;;) {
        int st = 0;
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid)
            return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
        if (r < 0 || t_now() > until)
            return -1;
        t_sleep(0.005);
    }
}

/* Runs the hub to its end; `said` receives what it wrote to stderr. */
static int t_run(const char *const *args, const char **said)
{
    static const THow plain = {0};
    const char *err = t_path("err");
    int out;
    t_write(err, "", 0);
    pid_t pid = t_spawn(&plain, args, NULL, err, &out, NULL);
    int rc = t_wait(pid, 10);
    if (rc < 0) { /* it took what it had to refuse, and is serving */
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
    }
    close(out);
    const char *text = t_read(err, NULL);
    if (said)
        *said = text;
    return rc;
}

#define RUN(...) t_run(ARGS(__VA_ARGS__), NULL)
#define RUN_SAID(said, ...) t_run(ARGS(__VA_ARGS__), said)

static const char *t_errtext(const THub *h) { return t_read(h->err, NULL); }

/* Stops the hub and returns its exit status; `said` receives its stderr. */
static int t_stop(THub *h, const char **said)
{
    static char piped[8192];
    size_t n = 0;
    CHECK(h->pid > 0);
    kill(h->pid, SIGTERM);
    if (h->errpipe >= 0) {
        ssize_t r;
        while (n < sizeof piped - 1 && (r = read(h->errpipe, piped + n, sizeof piped - 1 - n)) > 0)
            n += (size_t)r;
        piped[n] = 0;
        close(h->errpipe);
    }
    int rc = h->ended ? h->status : t_wait(h->pid, 10);
    if (rc < 0) {
        kill(h->pid, SIGKILL);
        waitpid(h->pid, NULL, 0);
    }
    close(h->out);
    h->pid = 0;
    if (said)
        *said = h->errpipe >= 0 ? piped : t_read(h->err, NULL);
    return rc;
}

/* Every hub still running ends well, with no sanitizer report. */
static void t_finish(void)
{
    for (int i = 0; i < 4; i++) {
        if (!t_hubs[i].pid)
            continue;
        const char *said;
        int rc = t_stop(&t_hubs[i], &said);
        if (rc != 0 || strstr(said, "Sanitizer") || strstr(said, "runtime error")) {
            printf("  hub exit %d:\n%s\n", rc, said);
            longjmp(t_abort, 1);
        }
    }
    for (int i = 0; i < t_nsocks; i++)
        close(t_socks[i]);
    t_nsocks = 0;
}

/* The newest complete "ethhub stats" line, after asking for one. */
static const char *t_stats(const THub *h)
{
    static char line[2048];
    int before = 0;
    for (const char *p = t_errtext(h); (p = strstr(p, "ethhub stats")) && strchr(p, '\n'); p++)
        before++;
    CHECK(kill(h->pid, SIGUSR1) == 0);
    for (int tries = 0; tries < 2000; tries++) {
        int n = 0;
        const char *last = NULL;
        for (const char *p = t_errtext(h); (p = strstr(p, "ethhub stats")) && strchr(p, '\n'); p++) {
            last = p;
            n++;
        }
        if (n > before) {
            snprintf(line, sizeof line, "%.*s", (int)strcspn(last, "\n"), last);
            return line;
        }
        t_sleep(0.005);
    }
    const bool hub_printed_stats = false;
    CHECK(hub_printed_stats);
    return "";
}

static long long t_stat(const THub *h, const char *name)
{
    char key[64];
    snprintf(key, sizeof key, " %s=", name);
    const char *p = strstr(t_stats(h), key);
    CHECK(p != NULL);
    return strtoll(p + strlen(key), NULL, 10);
}

/* Waits until the hubs have processed everything sent so far: a hub reads what
 * has arrived before it answers SIGUSR1.  Twice, for what one hub passes on to
 * another. */
static void t_settle(void)
{
    for (int round = 0; round < 2; round++) {
        for (int i = 0; i < 4; i++) {
            THub *h = &t_hubs[i];
            int st;
            if (!h->pid || h->ended)
                continue;
            if (waitpid(h->pid, &st, WNOHANG) == h->pid) {
                h->ended = true;
                h->status = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
            } else if (h->errpipe >= 0) { /* its counters cannot be read */
                t_sleep(0.15);
            } else {
                t_stats(h);
            }
        }
    }
}

/* Moves the hub's clock on; everything sent before counts as earlier. */
static void t_advance(THub *h, int seconds)
{
    t_settle();
    h->now += seconds;
    t_write_clock(h);
}

/* ---- clients and frames ------------------------------------------------ */

static int t_client(void)
{
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(s >= 0 && t_nsocks < 64);
    t_socks[t_nsocks++] = s;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(0x7F000001u);
    CHECK(bind(s, (struct sockaddr *)&a, sizeof a) == 0);
    return s;
}

static int t_port_of(int s)
{
    struct sockaddr_in a = {0};
    socklen_t n = sizeof a;
    CHECK(getsockname(s, (struct sockaddr *)&a, &n) == 0);
    return ntohs(a.sin_port);
}

static void t_send(const THub *h, int s, const void *data, size_t n)
{
    CHECK(sendto(s, data, n, 0, (const struct sockaddr *)&h->addr, sizeof h->addr) == (ssize_t)n);
}

static void t_hello(const THub *h, int s) { t_send(h, s, "", 0); }

typedef struct {
    size_t n;
    uint8_t b[1600];
} TFrame;

/* mac(n) is 02:00:00:00:00:n; -1 is the broadcast address. */
static void t_mac(int n, uint8_t out[6])
{
    memset(out, n < 0 ? 0xff : 0, 6);
    if (n >= 0) {
        out[0] = 2;
        out[5] = (uint8_t)n;
    }
}

static TFrame t_frame_raw(const uint8_t dst[6], const uint8_t src[6], size_t payload, int fill)
{
    TFrame f;
    CHECK(14 + payload <= sizeof f.b);
    memcpy(f.b, dst, 6);
    memcpy(f.b + 6, src, 6);
    f.b[12] = 8;
    f.b[13] = 0;
    memset(f.b + 14, fill, payload);
    f.n = 14 + payload;
    return f;
}

static TFrame t_sized(int dst, int src, size_t payload, int fill)
{
    uint8_t d[6], s[6];
    t_mac(dst, d);
    t_mac(src, s);
    return t_frame_raw(d, s, payload, fill);
}

#define BC (-1)
static TFrame t_frame(int dst, int src) { return t_sized(dst, src, 46, 'x'); }

static void t_put(const THub *h, int s, TFrame f) { t_send(h, s, f.b, f.n); }

static uint8_t t_rx[65535];

/* The length of the next datagram within `secs`, or -1. */
static long t_recv(int s, double secs)
{
    struct pollfd p = {s, POLLIN, 0};
    if (poll(&p, 1, (int)(secs * 1000)) <= 0)
        return -1;
    return (long)recv(s, t_rx, sizeof t_rx, 0);
}

static bool t_got(int s, const TFrame f)
{
    return t_recv(s, 0.5) == (long)f.n && memcmp(t_rx, f.b, f.n) == 0;
}

/* nothing arrives within 0.3 s */
static bool t_silent(int s) { return t_recv(s, 0.3) < 0; }
static bool t_some(int s) { return t_recv(s, 0.5) >= 0; }

static void t_drain_one(int s)
{
    while (recv(s, t_rx, sizeof t_rx, MSG_DONTWAIT) >= 0) {
    }
}

static void t_drain3(int a, int b, int c)
{
    t_drain_one(a);
    t_drain_one(b);
    t_drain_one(c);
}

/* Takes one datagram from each, if one is there within 0.5 s. */
static void t_take2(int a, int b)
{
    t_recv(a, 0.5);
    t_recv(b, 0.5);
}

/* Registers three clients. */
static void t_join3(const THub *h, int *a, int *b, int *c)
{
    *a = t_client();
    *b = t_client();
    *c = t_client();
    t_hello(h, *a);
    t_hello(h, *b);
    t_hello(h, *c);
    t_settle();
}

#define THREE(...)                \
    THub *h = START(__VA_ARGS__); \
    int a, b, c;                  \
    t_join3(h, &a, &b, &c)
#define THREE_CLOCKED(...)                \
    THub *h = START_CLOCKED(__VA_ARGS__); \
    int a, b, c;                          \
    t_join3(h, &a, &b, &c)

static void t_join_n(const THub *h, int *s, int n)
{
    for (int i = 0; i < n; i++) {
        s[i] = t_client();
        t_hello(h, s[i]);
    }
    t_settle();
}

/* The 13-byte keyed hello (docs/features/ETHHUB.md), written out here and not
 * taken from hub_key.h, so that a change to the wire format is noticed. */
static void t_key_hello(const char *key, uint32_t t, uint8_t out[13])
{
    uint8_t msg[20] = "ethhub-hello-v1"; /* then the first 5 bytes of the hello */
    uint8_t tag[32];
    HmacKey hk;
    out[0] = 0xE7;
    for (int k = 0; k < 4; k++) /* big-endian */
        out[1 + k] = (uint8_t)(t >> (24 - 8 * k));
    hmac_key_setup(&hk, (const uint8_t *)key, strlen(key));
    memcpy(msg + 15, out, 5);
    hmac_fast(&hk, msg, sizeof msg, tag);
    memcpy(out + 5, tag, 8);
}

static uint32_t t_unix(void) { return (uint32_t)time(NULL); }

static void t_keyed_at(const THub *h, int s, const char *key, uint32_t t)
{
    uint8_t d[13];
    t_key_hello(key, t, d);
    t_send(h, s, d, sizeof d);
}

static void t_keyed(const THub *h, int s) { t_keyed_at(h, s, KEY, t_unix()); }

static int t_count(const char *text, const char *what)
{
    int n = 0;
    for (const char *p = text; (p = strstr(p, what)); p += strlen(what))
        n++;
    return n;
}

static const char *t_connect_arg(const THub *h)
{
    static char arg[32];
    snprintf(arg, sizeof arg, "127.0.0.1:%u", ntohs(h->addr.sin_port));
    return arg;
}

/* ---- tests: forwarding ------------------------------------------------- */

static void hello_registers_without_traffic(void)
{
    THREE(NULL);
    CHECK_EQ(t_stat(h, "clients"), 3);
    CHECK_EQ(t_stat(h, "hellos"), 3);
    CHECK_EQ(t_stat(h, "rx_frames"), 0);
    t_put(h, a, t_frame(BC, 1)); /* a registered but silent client receives floods */
    CHECK(t_some(b));
    CHECK(t_some(c));
}

static void broadcast_floods_not_to_sender(void)
{
    THREE(NULL);
    TFrame f = t_frame(BC, 1);
    t_put(h, a, f);
    CHECK(t_got(b, f));
    CHECK(t_got(c, f));
    CHECK(t_silent(a));
}

static void multicast_floods(void)
{
    THREE(NULL);
    static const uint8_t group[6] = {1, 0, 0x5e, 0, 0, 1};
    uint8_t src[6];
    t_mac(1, src);
    TFrame f = t_frame_raw(group, src, 46, 'x');
    t_put(h, a, f);
    CHECK(t_got(b, f));
    CHECK(t_got(c, f));
    CHECK(t_silent(a));
}

static void unicast_to_learned_mac(void)
{
    THREE(NULL);
    t_put(h, b, t_frame(BC, 2)); /* teaches the hub: mac 2 is behind b */
    t_take2(a, c);
    TFrame f = t_frame(2, 1);
    t_put(h, a, f);
    CHECK(t_got(b, f));
    CHECK(t_silent(c));
    CHECK(t_silent(a));
    CHECK_EQ(t_stat(h, "unicast"), 1);
}

static void unknown_unicast_floods(void)
{
    THREE(NULL);
    TFrame f = t_frame(9, 1);
    t_put(h, a, f);
    CHECK(t_got(b, f));
    CHECK(t_got(c, f));
    CHECK(t_silent(a));
    CHECK_EQ(t_stat(h, "unknown_unicast"), 1);
}

static void mac_moves_between_clients(void)
{
    THREE("--mac-move=allow");
    t_put(h, b, t_frame(BC, 2));
    t_take2(a, c);
    t_put(h, c, t_frame(BC, 2)); /* mac 2 moved to c */
    t_take2(a, b);
    TFrame f = t_frame(2, 1);
    t_put(h, a, f);
    CHECK(t_got(c, f));
    CHECK(t_silent(b));
}

static void dst_on_same_port_not_echoed(void)
{
    THREE(NULL);
    t_put(h, a, t_frame(BC, 1));
    t_take2(b, c);
    t_put(h, a, t_frame(1, 7)); /* the destination is behind the sender's own port */
    CHECK(t_silent(a));
    CHECK(t_silent(b));
}

static void size_limits(void)
{
    THREE(NULL);
    static uint8_t junk[9000];
    memset(junk, 0xff, sizeof junk);
    t_send(h, a, junk, 1);
    t_send(h, a, junk, 5);
    t_send(h, a, junk, 13);
    t_put(h, a, t_sized(BC, 1, 1515 - 14, 'y')); /* one byte too long */
    t_send(h, a, junk, sizeof junk);
    CHECK(t_silent(b));
    TFrame small = t_sized(BC, 1, 0, 'z'), big = t_sized(BC, 1, 1514 - 14, 'z');
    t_put(h, a, small);
    t_put(h, a, big);
    CHECK(t_got(b, small));
    CHECK(t_got(b, big));
    CHECK_EQ(t_stat(h, "dropped_short"), 3);
    CHECK_EQ(t_stat(h, "dropped_long"), 2);
}

static void client_ageing(void)
{
    THREE_CLOCKED("--client-timeout", "2");
    for (int i = 0; i < 4; i++) { /* a stays alive, b and c expire */
        t_advance(h, 1);
        t_hello(h, a);
    }
    t_settle();
    CHECK_EQ(t_stat(h, "clients"), 1);
    CHECK_EQ(t_stat(h, "clients_expired"), 2);
    t_hello(h, c); /* c returns */
    t_settle();
    TFrame f = t_frame(BC, 1);
    t_put(h, a, f);
    CHECK(t_got(c, f));
    CHECK(t_silent(b));
}

static void mac_ageing(void)
{
    THREE_CLOCKED("--mac-timeout", "2");
    t_put(h, b, t_frame(BC, 2));
    t_take2(a, c);
    TFrame f = t_frame(2, 1);
    t_put(h, a, f);
    CHECK(t_got(b, f));
    CHECK(t_silent(c));
    t_advance(h, 4);
    t_stats(h); /* the hub has been round its loop since the clock moved */
    t_put(h, a, f); /* mac 2 is forgotten: floods */
    CHECK(t_got(b, f));
    CHECK(t_got(c, f));
    CHECK(t_stat(h, "macs_expired") >= 1);
}

/* A MAC kept for its talking owner must not hide behind younger ones. */
static void mac_expires_by_its_owners_silence(void)
{
    THREE_CLOCKED("--mac-timeout", "300", "--client-timeout", "600");
    t_put(h, a, t_frame(BC, 1));
    t_advance(h, 50);
    t_hello(h, a); /* the last word from a */
    t_advance(h, 150);
    t_put(h, b, t_frame(BC, 2));
    t_advance(h, 100);
    t_stats(h);
    CHECK_EQ(t_stat(h, "macs"), 2);
    t_advance(h, 60);
    t_stats(h);
    CHECK_EQ(t_stat(h, "macs"), 1);
    (void)c;
}

static void client_table_bound(void)
{
    THub *h = START("--max-clients", "2");
    int a = t_client(), b = t_client(), c = t_client();
    t_hello(h, a);
    t_hello(h, b);
    t_hello(h, c);
    t_settle();
    t_put(h, c, t_frame(BC, 3)); /* not registered: ignored */
    TFrame f = t_frame(BC, 1);
    t_put(h, a, f);
    CHECK(t_got(b, f));
    CHECK(t_silent(c));
    CHECK(t_silent(a));
    CHECK_EQ(t_stat(h, "clients"), 2);
    CHECK_EQ(t_stat(h, "dropped_full"), 2);
}

static void mac_table_bound(void)
{
    THub *h = START("--max-macs", "3", "--max-macs-per-client", "0");
    int a = t_client(), b = t_client();
    t_hello(h, a);
    t_hello(h, b);
    t_put(h, b, t_frame(BC, 1)); /* b's own entry: live, so kept */
    t_recv(a, 0.5);
    for (int i = 10; i < 20; i++) {
        t_put(h, a, t_frame(BC, i));
        t_recv(b, 0.5);
    }
    CHECK_EQ(t_stat(h, "macs"), 3);
    CHECK_EQ(t_stat(h, "macs_evicted"), 8);
    TFrame f = t_frame(19, 1); /* the newest entry still unicasts */
    t_put(h, b, f);
    CHECK(t_got(a, f));
}

/* ---- tests: capture ---------------------------------------------------- */

static uint32_t t_host32(const unsigned char *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static void pcap(void)
{
    const char *path = t_path("pcap");
    THub *h = START("--pcap", path);
    int a = t_client(), b = t_client();
    t_hello(h, a);
    t_hello(h, b);
    TFrame f1 = t_frame(BC, 1), f2 = t_sized(1, 2, 100, 'q');
    t_put(h, a, f1);
    t_recv(b, 0.5);
    t_put(h, b, f2);
    t_recv(a, 0.5);
    t_stats(h);
    size_t len = 0;
    const unsigned char *d = (const unsigned char *)t_read(path, &len);
    CHECK(len >= 24);
    /* the header is in the host's byte order, which the magic number tells */
    CHECK_EQ(t_host32(d), 0xA1B2C3D4u);
    uint16_t version[2];
    memcpy(version, d + 4, 4);
    CHECK_EQ(version[0], 2);
    CHECK_EQ(version[1], 4);
    CHECK_EQ(t_host32(d + 20), 1); /* Ethernet */
    const TFrame *want[2] = {&f1, &f2};
    size_t off = 24;
    for (int i = 0; i < 2; i++) {
        CHECK(off + 16 <= len);
        uint32_t caplen = t_host32(d + off + 8);
        CHECK_EQ(caplen, t_host32(d + off + 12));
        CHECK_EQ(caplen, want[i]->n);
        CHECK(memcmp(d + off + 16, want[i]->b, caplen) == 0);
        off += 16 + caplen;
    }
    CHECK_EQ(off, len);
}

static void pcap_on_a_full_disk_is_reported(void)
{
    const char *said;
    if (access("/dev/full", W_OK) != 0) /* the header cannot be written */
        return;
    CHECK_EQ(RUN_SAID(&said, "--listen", "127.0.0.1:0", "--pcap", "/dev/full"), 1);
    CHECK(strstr(said, "--pcap /dev/full: write failed"));
}

static void pcap_that_fills_up_later_ends_with_status_1(void)
{
    const char *path = t_path("pcap");
    THub *h = t_start_how((THow){.small_disk = true}, ARGS("--pcap", path));
    int a = t_client(), b = t_client();
    t_hello(h, a);
    t_hello(h, b);
    t_put(h, a, t_frame(BC, 1));
    t_recv(b, 0.5);
    t_put(h, a, t_sized(BC, 1, 200, 'q'));
    CHECK(t_some(b)); /* the hub goes on forwarding */
    const char *said;
    CHECK_EQ(t_stop(h, &said), 1);
    CHECK(strstr(said, "the capture is incomplete"));
}

/* ---- tests: a random storm --------------------------------------------- */

static uint32_t t_seed = 12345;

static uint32_t t_rand(uint32_t below)
{
    t_seed ^= t_seed << 13;
    t_seed ^= t_seed >> 17;
    t_seed ^= t_seed << 5;
    return t_seed % below;
}

/* Noise of any length, half of it addressed like a real frame */
static size_t fuzz_frame(uint8_t *d)
{
    uint32_t r = t_rand(100);
    size_t n = r < 10 ? t_rand(20) : r < 15 ? 1500 + t_rand(7500) : 14 + t_rand(1501);
    for (size_t k = 0; k < n; k++)
        d[k] = (uint8_t)t_rand(256);
    if (n >= 14 && t_rand(2)) {
        uint32_t kind = t_rand(3);
        if (kind == 0)
            memset(d, 0xff, 6);
        else if (kind == 1)
            t_mac((int)t_rand(8), d);
        else
            memcpy(d, (const uint8_t[]){0x01, 0x00, 0x5e}, 3);
        t_mac(1 + (int)t_rand(11), d + 6);
    }
    return n;
}

static void fuzz_does_not_crash(void)
{
    THREE_CLOCKED("--max-clients", "8", "--max-macs", "16", "--max-macs-per-client", "2",
                  "--verbose");
    int socks[6], sent = 0;
    static uint8_t d[9000];
    for (int i = 0; i < 6; i++)
        socks[i] = t_client();
    for (int i = 0; i < 6000; i++) {
        size_t n = fuzz_frame(d);
        if (sendto(socks[t_rand(6)], d, n, MSG_DONTWAIT, (const struct sockaddr *)&h->addr,
                   sizeof h->addr) == (ssize_t)n)
            sent++;
        if (i % 200 == 0) { /* so that socket buffers do not clog the test */
            for (int k = 0; k < 6; k++)
                t_drain_one(socks[k]);
            t_drain3(a, b, c);
            t_sleep(0.02);
        }
    }
    CHECK(sent > 5000);
    t_settle(); /* still alive and sane */
    t_drain3(a, b, c);
    t_advance(h, 5); /* the storm spent the hub's flood budget */
    TFrame f = t_frame(BC, 100); /* a MAC the storm never used */
    t_put(h, a, f);
    bool got = false;
    for (double until = t_now() + 15; !got && t_now() < until;) /* skip any backlog */
        got = t_recv(b, 0.3) == (long)f.n && memcmp(t_rx, f.b, f.n) == 0;
    CHECK(got);
    CHECK(t_stat(h, "clients") <= 8);
    CHECK(t_stat(h, "macs") <= 16);
}

/* ---- tests: who may join ----------------------------------------------- */

static void default_listen_address_is_loopback(void)
{
    /* no address in --listen: must not fall back to 0.0.0.0 */
    THub *h = t_start_how((THow){.listen = "0"}, ARGS(NULL));
    CHECK(strstr(t_errtext(h), "bound to 127.0.0.1:"));
    CHECK(!strstr(t_errtext(h), "WARNING"));
}

static void non_loopback_listen_warns(void)
{
    THub *h = t_start_how((THow){.listen = "0.0.0.0:0"}, ARGS("--allow", "127.0.0.0/8"));
    CHECK(strstr(t_errtext(h), "WARNING"));
    CHECK(!strstr(t_errtext(h), "Use --allow")); /* already restricted */
    int c = t_client();
    t_hello(h, c);
    t_settle();
    CHECK_EQ(t_stat(h, "clients"), 1);
}

static void allow_restricts_who_can_join(void)
{
    THub *h = START("--allow", "10.0.0.0/8", "--allow", "192.168.0.0/16");
    int a = t_client(), b = t_client();
    t_hello(h, a);
    t_put(h, b, t_frame(BC, 1));
    t_settle();
    CHECK_EQ(t_stat(h, "clients"), 0);
    CHECK_EQ(t_stat(h, "dropped_denied"), 2);
    CHECK_EQ(t_stat(h, "rx_frames"), 0);
    CHECK(t_silent(a));
}

static void allow_admits_matching_sources(void)
{
    THub *h = START("--allow", "10.0.0.0/8", "--allow", "127.0.0.1");
    int s[2];
    t_join_n(h, s, 2);
    CHECK_EQ(t_stat(h, "clients"), 2);
    CHECK_EQ(t_stat(h, "dropped_denied"), 0);
}

static void uplink_joins_other_hub(void)
{
    THub *h1 = START(NULL);
    int a = t_client();
    t_hello(h1, a);
    THub *h2 = START_CLOCKED("--connect", t_connect_arg(h1), "--client-timeout", "2");
    int b = t_client();
    t_hello(h2, b);
    for (double until = t_now() + 15; t_stat(h1, "clients") < 2 && t_now() < until;) {
    } /* h2's uplink hello */
    TFrame f = t_frame(BC, 1);
    t_put(h1, a, f);
    CHECK(t_got(b, f));
    TFrame g = t_frame(1, 2); /* the reply is learned through the uplink: unicast */
    t_put(h2, b, g);
    CHECK(t_got(a, g));
    t_advance(h2, 4); /* the pinned uplink outlives h2's client timeout */
    t_hello(h2, b);
    t_settle();
    t_put(h1, a, f);
    CHECK(t_got(b, f));
}

/* ---- tests: the command line ------------------------------------------- */

static void the_message_names_the_bad_option(void)
{
    static const char *const rows[][4] = {
        {"--bogus", NULL, NULL, "unknown option: --bogus"},
        {"--max-clients", "0", NULL, "bad --max-clients"},
        {"--pcap=", NULL, NULL, "--pcap needs a value"},
        {"--rate", "x", NULL, "bad --rate"},
        {"--listen", "127.0.0.1:99999", NULL, "bad --listen port"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        const char *said;
        CHECK_EQ(RUN_SAID(&said, rows[i][0], rows[i][1]), 2);
        CHECK(strstr(said, rows[i][3]));
    }
}

static void bad_args(void)
{
    static const char *const rows[][2] = {
        {"--listen", "x:99999"},      {"--max-clients", "0"},       {"--bogus", NULL},
        {"--allow", "nonsense"},      {"--allow", "10.0.0.0/33"},   {"--allow", "10.0.0.0/"},
        {"--max-macs", "4097"},       {"--max-macs-per-client", "-1"}, {"--hint-after", "0"},
        {"--trunk", "x"},             {"--trunk", "1.2.3.4:0"},     {"--max-per-hello", "0"},
        {"--max-macs-per-trunk", "-1"}, {"--mac-move", "maybe"},    {"--rate", "0"},
        {"--rate", "5,0"},            {"--rate", "x"},              {"--flood-rate", "-1"},
        {"--max-per-ip", "-1"},       {"--live-window", "0"},       {"--rate", NULL},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        int rc = RUN(rows[i][0], rows[i][1]);
        if (rc != 2)
            printf("  %s %s\n", rows[i][0], rows[i][1] ? rows[i][1] : "");
        CHECK_EQ(rc, 2);
    }
}

/* ---- tests: tables ----------------------------------------------------- */

static TFrame t_numbered(int number)
{
    uint8_t dst[6], src[6] = {2, 0, 0, 0, (uint8_t)(number >> 8), (uint8_t)number};
    t_mac(BC, dst);
    return t_frame_raw(dst, src, 46, 'x');
}

static void mac_table_large_and_lru(void)
{
    THub *h = START("--max-macs", "4096", "--max-macs-per-client", "0", "--no-rate");
    int a = t_client(), b = t_client();
    t_hello(h, a);
    t_hello(h, b);
    uint8_t all[6], own[6] = {2, 1, 0, 0, 0, 1}, one[6];
    t_mac(BC, all);
    t_put(h, b, t_frame_raw(all, own, 46, 'x')); /* live, so never evicted for a's */
    for (int i = 0; i < 5000; i++) {
        t_put(h, a, t_numbered(i));
        if (i % 50 == 49) /* wait for the hub: a busy host would drop an unpaced burst */
            for (int k = 0; k < 50; k++)
                CHECK(t_recv(b, 10) >= 0);
    }
    t_settle();
    t_drain_one(a);
    t_drain_one(b);
    CHECK_EQ(t_stat(h, "macs"), 4096);
    CHECK_EQ(t_stat(h, "macs_evicted"), 5001 - 4096);
    t_mac(1, one);
    uint8_t newest[6] = {2, 0, 0, 0, 4999 >> 8, 4999 & 0xff}, oldest[6] = {2, 0, 0, 0, 0, 0};
    TFrame f = t_frame_raw(newest, one, 46, 'x');
    t_put(h, b, f);
    CHECK(t_got(a, f));
    TFrame g = t_frame_raw(oldest, one, 46, 'x'); /* evicted: floods */
    t_put(h, b, g);
    CHECK(t_got(a, g));
    CHECK(t_stat(h, "unknown_unicast") >= 1);
}

static void mac_eviction_is_least_recently_seen(void)
{
    THREE("--max-macs", "4", "--max-macs-per-client", "0", "--no-rate");
    for (int i = 10; i <= 12; i++)
        t_put(h, a, t_frame(BC, i));
    t_put(h, b, t_frame(BC, 1)); /* the table is now full */
    t_settle();
    t_put(h, a, t_frame(BC, 10)); /* 10 is refreshed: 11 is the oldest */
    t_put(h, a, t_frame(BC, 13)); /* evicts 11 */
    t_settle();
    t_drain3(a, b, c);
    TFrame f = t_frame(10, 1);
    t_put(h, b, f);
    CHECK(t_got(a, f));
    CHECK(t_silent(c)); /* 10 survived: unicast */
    TFrame g = t_frame(11, 1);
    t_put(h, b, g);
    CHECK(t_got(c, g)); /* 11 was evicted: flooded */
}

/* ---- tests: MAC pinning ------------------------------------------------ */

static void mac_pinned_to_live_owner(void)
{
    THREE(NULL);
    t_put(h, b, t_frame(BC, 2));
    t_take2(a, c);
    t_put(h, c, t_frame(BC, 2)); /* c tries to take mac 2 over */
    CHECK(t_silent(a));
    CHECK(t_silent(b)); /* the spoofed frame is dropped, not forwarded */
    TFrame f = t_frame(2, 1);
    t_put(h, a, f);
    CHECK(t_got(b, f));
    CHECK(t_silent(c));
    CHECK_EQ(t_stat(h, "dropped_macmove"), 1);
}

static void mac_move_allowed_after_owner_goes_quiet(void)
{
    THREE_CLOCKED("--live-window", "1");
    t_put(h, b, t_frame(BC, 2));
    t_take2(a, c);
    t_advance(h, 3); /* b is silent: not live any more */
    t_hello(h, c);
    t_put(h, c, t_frame(BC, 2));
    t_take2(a, b);
    TFrame f = t_frame(2, 1);
    t_put(h, a, f);
    CHECK(t_got(c, f));
    CHECK(t_silent(b));
    CHECK_EQ(t_stat(h, "dropped_macmove"), 0);
}

static void mac_stays_pinned_while_owner_sends_keepalives(void)
{
    THREE_CLOCKED("--live-window", "2");
    t_put(h, b, t_frame(BC, 2));
    t_take2(a, c);
    for (int i = 0; i < 4; i++) { /* b only says hello */
        t_advance(h, 1);
        t_hello(h, b);
    }
    t_settle();
    t_put(h, c, t_frame(BC, 2));
    t_settle();
    CHECK_EQ(t_stat(h, "dropped_macmove"), 1);
}

static void mac_move_allow_option_forms(void)
{
    for (int form = 0; form < 2; form++) {
        const char *const two[] = {"--mac-move", "allow", NULL}, *const one[] = {"--mac-move=allow", NULL};
        THub *h = t_start_how((THow){0}, form ? one : two);
        int a, b, c;
        t_join3(h, &a, &b, &c);
        t_put(h, b, t_frame(BC, 2));
        t_take2(a, c);
        t_put(h, c, t_frame(BC, 2));
        t_settle();
        CHECK_EQ(t_stat(h, "dropped_macmove"), 0);
        t_finish();
    }
}

/* ---- tests: rate limits ------------------------------------------------ */

static void t_repeat(const THub *h, int s, TFrame f, int times)
{
    for (int i = 0; i < times; i++)
        t_put(h, s, f);
}

static void frame_rate_limit(void)
{
    THREE_CLOCKED("--rate", "20");
    t_repeat(h, a, t_frame(7, 1), 300);
    t_settle();
    CHECK(t_stat(h, "dropped_rate") > 250);
    CHECK(t_stat(h, "rx_frames") < 50);
    CHECK_EQ(t_stat(h, "rx_frames") + t_stat(h, "dropped_rate"), 300);
    TFrame f = t_frame(BC, 3); /* another client is not affected */
    t_put(h, b, f);
    CHECK(t_got(a, f));
}

static void byte_rate_limit(void)
{
    THREE_CLOCKED("--rate", "100000,2000");
    t_repeat(h, a, t_sized(7, 1, 986, 'p'), 10); /* 1000 bytes each */
    t_settle();
    CHECK(t_stat(h, "rx_frames") <= 3);
    CHECK(t_stat(h, "dropped_rate") >= 7);
}

static void no_rate(void)
{
    THREE("--rate", "10", "--no-rate", "--flood-rate", "1000");
    t_repeat(h, a, t_frame(BC, 1), 400);
    t_settle();
    CHECK_EQ(t_stat(h, "dropped_rate"), 0);
    CHECK_EQ(t_stat(h, "dropped_flood"), 0);
    CHECK_EQ(t_stat(h, "rx_frames"), 400);
}

static void default_rate_is_generous(void)
{
    THREE(NULL);
    t_repeat(h, a, t_sized(BC, 1, 1000, 'd'), 500);
    t_settle();
    CHECK_EQ(t_stat(h, "dropped_rate"), 0);
}

/* Ten clients flood at once, each inside its own budget; the hub after it */
static THub *t_ten_flooders(void)
{
    /* clocked: nothing refills however long the sending takes */
    THub *h = START_CLOCKED("--flood-rate", "100000"); /* 50 KB a client, 200 KB the hub */
    int s[10];
    t_join_n(h, s, 10);
    for (int k = 0; k < 10; k++)
        t_repeat(h, s[k], t_sized(BC, k + 1, 1500, 'b'), 3);
    t_settle();
    return h;
}

static void flood_cap_per_client(void)
{
    THub *h = START_CLOCKED("--flood-rate", "100000"); /* 50 KB deep */
    int s[10];
    t_join_n(h, s, 10);
    t_repeat(h, s[0], t_sized(BC, 1, 1500, 'b'), 20); /* 9 copies are 13.6 KB a flood */
    t_settle();
    CHECK(t_stat(h, "dropped_flood") >= 14);
    CHECK(t_stat(h, "tx_frames") <= 6LL * 9);
    t_put(h, s[1], t_frame(BC, 2)); /* another client can still flood */
    CHECK(t_some(s[2]));
}

static void flood_cap_global(void)
{
    THub *h = t_ten_flooders();
    CHECK(t_stat(h, "dropped_flood") >= 3);
    CHECK(t_stat(h, "tx_frames") < 30LL * 9);
}

static void flood_cap_off(void)
{
    THub *h = START("--flood-rate", "0");
    int s[10];
    t_join_n(h, s, 10);
    t_repeat(h, s[0], t_sized(BC, 1, 1500, 'b'), 30);
    t_settle();
    CHECK_EQ(t_stat(h, "dropped_flood"), 0);
}

/* ---- tests: the client table ------------------------------------------- */

static void full_table_evicts_idle_client(void)
{
    THub *h = START_CLOCKED("--max-clients", "2", "--live-window", "1");
    int a = t_client(), b = t_client(), c = t_client();
    t_put(h, a, t_frame(BC, 1));
    t_hello(h, b);
    t_advance(h, 3);
    t_hello(h, b); /* b is live, a idle: a is the victim */
    t_hello(h, c);
    t_settle();
    CHECK_EQ(t_stat(h, "clients"), 2);
    CHECK_EQ(t_stat(h, "clients_evicted"), 1);
    CHECK_EQ(t_stat(h, "dropped_full"), 0);
    TFrame f = t_frame(BC, 5);
    t_put(h, b, f);
    CHECK(t_got(c, f));
    CHECK(t_silent(a));
    t_put(h, c, t_frame(1, 6)); /* a's MAC went with it: floods to b */
    CHECK(t_some(b));
}

static void full_table_keeps_live_clients(void)
{
    THub *h = START("--max-clients", "2"); /* default live window 15 s */
    int s[3];
    t_join_n(h, s, 3);
    CHECK_EQ(t_stat(h, "clients"), 2);
    CHECK_EQ(t_stat(h, "dropped_full"), 1);
    CHECK_EQ(t_stat(h, "clients_evicted"), 0);
}

static void per_ip_client_cap(void)
{
    THub *h = START("--max-per-ip", "2", "--max-clients", "10");
    int a = t_client(), b = t_client(), c = t_client();
    t_hello(h, a);
    t_hello(h, b);
    t_hello(h, c);
    t_put(h, c, t_frame(BC, 3));
    t_settle();
    CHECK_EQ(t_stat(h, "clients"), 2);
    CHECK_EQ(t_stat(h, "dropped_ip_cap"), 2);
    CHECK_EQ(t_stat(h, "rx_frames"), 0);
}

static void per_ip_cap_zero_is_unlimited(void)
{
    THub *h = START("--max-per-ip", "0", "--max-clients", "30");
    int s[20];
    t_join_n(h, s, 20);
    CHECK_EQ(t_stat(h, "clients"), 20);
}

static void loopback_is_exempt_from_default_per_ip_cap(void)
{
    THub *h = START("--max-clients", "30");
    int s[20];
    t_join_n(h, s, 20);
    CHECK_EQ(t_stat(h, "clients"), 20);
}

static void per_ip_refusal_is_logged(void)
{
    THub *h = START("--max-per-ip", "1");
    int s[2];
    t_join_n(h, s, 2);
    CHECK(strstr(t_errtext(h), "--max-per-ip"));
}

/* ---- tests: authentication --------------------------------------------- */

static void key_file_must_be_private_and_long_enough(void)
{
    CHECK_EQ(RUN("--key-file", t_key(KEY, strlen(KEY), 0644)), 2);
    CHECK_EQ(RUN("--key-file", t_key(KEY, strlen(KEY), 0640)), 2);
    CHECK_EQ(RUN("--key-file", t_key("short", 5, 0600)), 2);
    CHECK_EQ(RUN("--key-file", t_key("\n\n\n", 3, 0600)), 2);
    CHECK_EQ(RUN("--key-file", "/nonexistent/key"), 2);
    /* a trailing newline is not part of the key */
    char arg[160];
    snprintf(arg, sizeof arg, "--key-file=%s", t_key(KEY "\n", strlen(KEY) + 1, 0600));
    THub *h = START(arg);
    int a = t_client();
    t_keyed(h, a);
    t_settle();
    CHECK_EQ(t_stat(h, "clients"), 1);
    CHECK(strstr(t_errtext(h), "authentication on"));
}

static void keyed_hub_drops_unauthenticated_sources(void)
{
    THub *h = START("--key-file", KEYFILE());
    int a = t_client(), b = t_client();
    t_keyed(h, a);
    t_hello(h, b);               /* an empty hello does not register */
    t_put(h, b, t_frame(BC, 2)); /* nor does a frame */
    t_settle();
    CHECK_EQ(t_stat(h, "clients"), 1);
    CHECK_EQ(t_stat(h, "dropped_unauth"), 2);
    CHECK_EQ(t_stat(h, "rx_frames"), 0);
    CHECK_EQ(t_stat(h, "hellos"), 1);
    t_put(h, a, t_frame(BC, 1)); /* and b cannot read the LAN's broadcasts */
    CHECK(t_silent(b));
}

static void keyed_hello_rejects_wrong_key_and_stale_time(void)
{
    THub *h = START("--key-file", KEYFILE(), "--auth-window", "30");
    int s = t_client();
    uint32_t now = t_unix();
    t_keyed_at(h, s, "another key, same length!", now);
    t_keyed_at(h, s, KEY, now - 600);
    t_keyed_at(h, s, KEY, now + 600);
    uint8_t d[13];
    t_key_hello(KEY, now, d);
    d[12] ^= 1;
    t_send(h, s, d, sizeof d);
    t_settle();
    CHECK_EQ(t_stat(h, "clients"), 0);
    CHECK_EQ(t_stat(h, "dropped_unauth"), 4);
    t_keyed_at(h, s, KEY, now - 20); /* inside the window */
    t_settle();
    CHECK_EQ(t_stat(h, "clients"), 1);
}

static void keyed_clients_talk_and_keep_alive(void)
{
    THub *h = START("--key-file", KEYFILE(), "--client-timeout", "3");
    int a = t_client(), b = t_client();
    t_keyed(h, a);
    t_keyed(h, b);
    t_settle();
    t_drain_one(a); /* the hub answers a keyed hello with an empty datagram */
    t_drain_one(b);
    TFrame f = t_frame(BC, 1), g = t_frame(1, 2);
    t_put(h, a, f);
    CHECK(t_got(b, f));
    t_put(h, b, g);
    CHECK(t_got(a, g));
    for (double until = t_now() + 4.5; t_now() < until;) { /* fresh hellos keep a alive */
        t_keyed(h, a); /* a repeat within the same second is a replay, ignored */
        t_sleep(0.4);
    }
    CHECK_EQ(t_stat(h, "clients"), 1);
    t_put(h, b, t_frame(BC, 2)); /* b expired: unauthenticated again */
    t_settle();
    CHECK_EQ(t_stat(h, "dropped_unauth"), 1);
}

static void unkeyed_hub_is_unchanged_by_keyed_hello(void)
{
    THub *h = START(NULL);
    int a = t_client();
    t_keyed(h, a); /* 13 bytes: too short for a frame, as before */
    t_hello(h, a);
    t_settle();
    CHECK_EQ(t_stat(h, "dropped_short"), 1);
    CHECK_EQ(t_stat(h, "hellos"), 1);
}

static void keyed_uplink(void)
{
    const char *kf = KEYFILE();
    THub *h1 = START("--key-file", kf);
    int a = t_client();
    t_keyed(h1, a);
    THub *h2 = START("--connect", t_connect_arg(h1), "--key-file", kf);
    int b = t_client();
    t_keyed(h2, b);
    t_sleep(1.0);
    t_drain_one(a);
    t_drain_one(b);
    TFrame f = t_frame(BC, 1), g = t_frame(1, 2);
    t_put(h1, a, f);
    CHECK(t_got(b, f));
    t_put(h2, b, g);
    CHECK(t_got(a, g));
}

static void keyed_hub_still_checks_the_allow_list(void)
{
    THub *h = START("--key-file", KEYFILE(), "--allow", "10.0.0.0/8");
    int a = t_client();
    t_keyed(h, a);
    t_settle();
    CHECK_EQ(t_stat(h, "clients"), 0);
    CHECK_EQ(t_stat(h, "dropped_denied"), 1);
}

/* ---- tests: pinning, trunks, fairness, replay --------------------------- */

static void mac_table_pressure_cannot_evict_live_owner(void)
{
    THREE("--max-macs", "8", "--max-macs-per-client", "0", "--no-rate");
    for (int i = 2; i <= 5; i++) {
        t_put(h, b, t_frame(BC, i));
        t_put(h, a, t_frame(BC, i + 10));
    }
    t_settle();
    for (int i = 20; i < 50; i++) /* c tries to push the others' MACs out */
        t_put(h, c, t_frame(BC, i));
    t_settle();
    t_drain3(a, b, c);
    CHECK_EQ(t_stat(h, "macs"), 8);
    CHECK(t_stat(h, "dropped_macfull") > 20);
    t_put(h, c, t_frame(BC, 2)); /* nor can it take mac 2 afterwards */
    TFrame f = t_frame(2, 1);
    t_put(h, a, f);
    CHECK(t_got(b, f));
    CHECK(t_silent(c));
    CHECK(t_stat(h, "dropped_macmove") >= 1);
}

static void per_client_mac_cap_evicts_only_its_own(void)
{
    THREE("--max-macs", "16", "--no-rate");
    t_put(h, b, t_frame(BC, 2));
    for (int i = 20; i < 50; i++)
        t_put(h, c, t_frame(BC, i));
    t_settle();
    t_drain3(a, b, c);
    CHECK_EQ(t_stat(h, "macs"), 1 + 8); /* 8 a client by default */
    CHECK_EQ(t_stat(h, "dropped_macfull"), 0);
    TFrame f = t_frame(2, 1);
    t_put(h, a, f);
    CHECK(t_got(b, f));
    CHECK(t_silent(c));
    TFrame g = t_frame(49, 1); /* c's newest is kept */
    t_put(h, a, g);
    CHECK(t_got(c, g));
}

static void per_client_mac_cap_option(void)
{
    THREE("--max-macs-per-client", "2", "--no-rate");
    for (int i = 20; i <= 22; i++)
        t_put(h, c, t_frame(BC, i));
    t_settle();
    CHECK_EQ(t_stat(h, "macs"), 2);
    (void)a;
    (void)b;
}

static void live_owner_keepalive_keeps_mac_entry(void)
{
    THREE("--mac-timeout", "2");
    t_put(h, b, t_frame(BC, 2));
    t_take2(a, c);
    for (double until = t_now() + 3.6; t_now() < until;) { /* b only sends hellos */
        t_hello(h, b);
        t_sleep(0.4);
    }
    t_drain3(a, b, c);
    TFrame f = t_frame(2, 1);
    t_put(h, a, f);
    CHECK(t_got(b, f));
    CHECK(t_silent(c)); /* unicast, not flooded */
    CHECK_EQ(t_stat(h, "macs_expired"), 0);
}

/* The trunk is a socket standing in for a child hub that --trunk names: made
 * first, so that the hub can be given its port, then it says hello. */
static const char *t_trunk_arg(int t)
{
    static char arg[32];
    snprintf(arg, sizeof arg, "127.0.0.1:%d", t_port_of(t));
    return arg;
}

static void trunk_can_take_mac_back_and_owns_while_quiet(void)
{
    int t = t_client();
    THub *h = START("--live-window", "1", "--trunk", t_trunk_arg(t));
    int a = t_client(), c = t_client();
    t_hello(h, a);
    t_hello(h, c);
    t_hello(h, t);
    t_put(h, a, t_frame(BC, 5)); /* mac 5 is a's */
    t_settle();
    t_drain3(a, c, t);
    t_sleep(2.5); /* a has been silent for longer than --live-window: gone */
    t_put(h, t, t_frame(BC, 5)); /* the trunk takes it back (the guest moved) */
    t_settle();
    t_drain3(a, c, t);
    TFrame f = t_frame(5, 9);
    t_put(h, c, f);
    CHECK(t_got(t, f));
    CHECK(t_silent(a));
    t_put(h, t, t_frame(BC, 6)); /* a MAC behind the trunk stays pinned while it is quiet */
    t_settle();
    t_sleep(2.5);
    t_put(h, a, t_frame(BC, 6));
    t_settle();
    CHECK_EQ(t_stat(h, "dropped_macmove"), 1);
}

static void flood_budget_heavy_senders_cannot_starve_light_ones(void)
{
    THub *h = START_CLOCKED("--flood-rate", "100000"); /* 50 KB a client, 200 KB the hub */
    int s[12];
    t_join_n(h, s, 12);
    for (int k = 0; k < 10; k++) /* ten clients flood hard */
        t_repeat(h, s[k], t_sized(BC, k + 1, 1500, 'b'), 3);
    t_settle();
    CHECK(t_stat(h, "dropped_flood") >= 3);
    for (int k = 0; k < 12; k++)
        t_drain_one(s[k]);
    TFrame f = t_frame(BC, 100); /* a quiet client's ARP still gets out */
    t_put(h, s[10], f);
    CHECK(t_got(s[11], f));
}

static void trunk_is_not_rate_limited(void)
{
    int t = t_client();
    THub *h = START("--rate", "20", "--flood-rate", "20000", "--max-macs-per-client", "2", "--trunk",
                    t_trunk_arg(t));
    int a = t_client();
    t_hello(h, a);
    t_hello(h, t);
    for (int i = 0; i < 150; i++)
        t_put(h, t, t_sized(BC, 20 + i % 40, 1000, 'u')); /* and many MACs */
    t_sleep(0.5);
    CHECK_EQ(t_stat(h, "dropped_rate"), 0);
    CHECK_EQ(t_stat(h, "dropped_flood"), 0);
    CHECK_EQ(t_stat(h, "rx_frames"), 150);
    CHECK_EQ(t_stat(h, "macs"), 40); /* nor does the per-client MAC cap apply */
}

static void untrusted_child_hub_is_limited_like_a_client(void)
{
    THub *h1 = START_CLOCKED("--rate", "20"); /* no --trunk: the child hub is one client */
    int a = t_client();
    t_hello(h1, a);
    THub *h2 = START("--connect", t_connect_arg(h1));
    int b = t_client();
    t_hello(h2, b);
    t_sleep(1.2);
    t_repeat(h2, b, t_frame(BC, 7), 150);
    t_sleep(0.5);
    CHECK(t_stat(h1, "dropped_rate") > 100);
}

static void keyed_hello_is_acknowledged_with_an_empty_datagram(void)
{
    THub *h = START("--key-file", KEYFILE());
    int a = t_client();
    t_keyed_at(h, a, "xxxxxxxxxxxxxxxxxxxx", t_unix()); /* wrong key: no answer */
    CHECK(t_silent(a));
    t_keyed(h, a);
    CHECK_EQ(t_recv(a, 0.5), 0);
    THub *plain = START(NULL); /* an unkeyed hub never answers an empty hello */
    int b = t_client();
    t_hello(plain, b);
    CHECK(t_silent(b));
}

static void keyed_hello_replay_is_refused(void)
{
    THub *h = START("--key-file", KEYFILE());
    int a = t_client();
    uint32_t now = t_unix();
    t_keyed_at(h, a, KEY, now);
    t_keyed_at(h, a, KEY, now); /* the same again */
    t_keyed_at(h, a, KEY, now - 5); /* older */
    t_settle();
    CHECK_EQ(t_stat(h, "dropped_replay"), 2);
    CHECK_EQ(t_stat(h, "hellos"), 1);
    t_keyed_at(h, a, KEY, now + 1); /* newer: fine */
    t_settle();
    CHECK_EQ(t_stat(h, "hellos"), 2);
}

static void keyed_membership_needs_fresh_hellos(void)
{
    THub *h = START("--key-file", KEYFILE(), "--client-timeout", "2");
    int a = t_client(), b = t_client();
    t_keyed(h, a);
    t_keyed(h, b);
    t_settle();
    for (double until = t_now() + 3.6; t_now() < until;) { /* frames do not keep a client */
        t_put(h, a, t_frame(BC, 1));
        t_sleep(0.3);
    }
    CHECK_EQ(t_stat(h, "clients"), 0);
    CHECK(t_stat(h, "dropped_unauth") > 0);
}

static void keyed_uplink_hint_when_peer_has_no_key(void)
{
    THub *h1 = START(NULL);
    THub *h2 = START("--connect", t_connect_arg(h1), "--key-file", KEYFILE(), "--hint-after", "2");
    t_sleep(3.6);
    CHECK_EQ(t_count(t_errtext(h2), "no traffic from the uplink"), 1);
}

static void keyed_uplink_no_hint_when_both_have_the_key(void)
{
    const char *kf = KEYFILE();
    THub *h1 = START("--key-file", kf);
    THub *h2 = START("--connect", t_connect_arg(h1), "--key-file", kf, "--hint-after", "2");
    t_sleep(3.6);
    CHECK(!strstr(t_errtext(h2), "no traffic from the uplink"));
}

static void key_file_must_be_a_regular_file(void)
{
    const char *fifo = t_path("fifo");
    CHECK(mkfifo(fifo, 0600) == 0);
    CHECK_EQ(RUN("--key-file", fifo), 2); /* and it did not block opening it */
}

static void key_of_one_repeated_byte_is_warned_about(void)
{
    THub *h = START("--key-file", t_key("aaaaaaaaaaaaaaaaaaaa", 20, 0600));
    CHECK(strstr(t_errtext(h), "WARNING"));
    CHECK(strstr(t_errtext(h), "same byte"));
}

static void trunk_cannot_take_a_live_guests_mac(void)
{
    int t = t_client();
    THub *h = START("--trunk", t_trunk_arg(t));
    int a = t_client(), c = t_client();
    t_put(h, a, t_frame(BC, 5));
    t_hello(h, c);
    t_hello(h, t);
    t_settle();
    t_drain3(a, c, t);
    t_put(h, t, t_frame(BC, 5)); /* a spoofed or hostile trunk */
    t_settle();
    CHECK_EQ(t_stat(h, "dropped_macmove"), 1);
    TFrame f = t_frame(5, 9);
    t_put(h, c, f);
    CHECK(t_got(a, f));
    CHECK(t_silent(t));
    t_put(h, a, t_frame(BC, 5)); /* and a is not locked out */
    t_settle();
    CHECK_EQ(t_stat(h, "dropped_macmove"), 1);
}

static void trunk_mac_flood_cannot_evict_guests(void)
{
    int t = t_client();
    THub *h = START("--max-macs", "64", "--max-macs-per-trunk", "16", "--trunk", t_trunk_arg(t));
    int a = t_client(), c = t_client();
    t_hello(h, a);
    t_hello(h, c);
    for (int i = 2; i <= 4; i++)
        t_put(h, a, t_frame(BC, i));
    t_hello(h, t);
    t_settle();
    for (int i = 0; i < 300; i++) { /* a MAC flood from the TAP side */
        TFrame m = t_numbered(i);
        m.b[7] = 9; /* 02:09:..: none of the guests' */
        t_put(h, t, m);
    }
    t_settle();
    t_drain3(a, c, t);
    CHECK_EQ(t_stat(h, "macs"), 3 + 16);
    CHECK_EQ(t_stat(h, "dropped_macfull"), 0);
    TFrame f = t_frame(3, 9);
    t_put(h, c, f);
    CHECK(t_got(a, f));
    CHECK(t_silent(t));
}

static void guests_can_evict_quiet_trunk_entries_but_not_fresh_ones(void)
{
    int t = t_client();
    THub *h = START_CLOCKED("--max-macs", "8", "--max-macs-per-trunk", "8", "--live-window", "2",
                            "--trunk", t_trunk_arg(t));
    int a = t_client();
    t_hello(h, a);
    t_hello(h, t);
    for (int i = 0; i < 8; i++) {
        TFrame m = t_numbered(i);
        m.b[7] = 9;
        t_put(h, t, m);
    }
    t_settle();
    t_put(h, a, t_frame(BC, 1)); /* the table is full of fresh trunk entries */
    t_settle();
    CHECK_EQ(t_stat(h, "dropped_macfull"), 1);
    t_advance(h, 4);
    t_put(h, a, t_frame(BC, 1));
    t_settle();
    CHECK_EQ(t_stat(h, "dropped_macfull"), 1);
    CHECK(t_stat(h, "macs_evicted") >= 1);
}

static void trunk_must_be_ip_and_port(void)
{
    static const char *const values[] = {"10.0.0.0/8", "127.0.0.1", "127.0.0.1/32"};
    for (int i = 0; i < 3; i++) {
        const char *said;
        CHECK_EQ(RUN_SAID(&said, "--trunk", values[i]), 2);
        CHECK(strstr(said, "ip:port"));
    }
}

static void trunk_refused_on_open_listen_without_key(void)
{
    const char *said;
    CHECK_EQ(RUN_SAID(&said, "--listen", "0.0.0.0:0", "--trunk", "10.0.0.1:5000"), 2);
    CHECK(strstr(said, "--trunk"));
    THub *h = t_start_how((THow){.listen = "0.0.0.0:0"}, ARGS("--trunk", "10.0.0.1:5000", "--allow",
                                                              "127.0.0.0/8", "--key-file", KEYFILE()));
    CHECK(strstr(t_errtext(h), "--trunk")); /* allowed with a key, but warned about */
    CHECK(strstr(t_errtext(h), "WARNING"));
}

static void flood_budget_is_always_charged_to_the_hub(void)
{
    THub *h = t_ten_flooders();
    CHECK(t_stat(h, "dropped_flood") >= 12);
    CHECK(t_stat(h, "tx_frames") <= 18LL * 9);
}

static void unkeyed_hub_reaches_keyed_hub_with_connect_key(void)
{
    const char *kf = KEYFILE();
    THub *k = START("--key-file", kf);
    int a = t_client();
    t_keyed(k, a);
    THub *u = START("--connect", t_connect_arg(k), "--connect-key", kf);
    int b = t_client();
    t_hello(u, b); /* a plain client of the unkeyed hub (think: QEMU) */
    t_sleep(1.2);
    t_drain_one(a);
    t_drain_one(b);
    TFrame f = t_frame(BC, 1), g = t_frame(1, 2);
    t_put(k, a, f);
    CHECK(t_got(b, f));
    t_put(u, b, g);
    CHECK(t_got(a, g));
}

static void connect_key_needs_connect_and_a_good_file(void)
{
    const char *said;
    CHECK_EQ(RUN("--connect-key", KEYFILE()), 2);
    CHECK_EQ(RUN_SAID(&said, "--connect", "127.0.0.1:9", "--connect-key", t_key(KEY, strlen(KEY), 0644)), 2);
    CHECK(strstr(said, "--connect-key")); /* the option that named the file */
    CHECK(!strstr(said, "--key-file "));
}

static void one_sniffed_hello_cannot_make_many_clients(void)
{
    THub *h = START("--key-file", KEYFILE(), "--max-per-hello", "4");
    uint8_t d[13];
    t_key_hello(KEY, t_unix(), d);
    for (int i = 0; i < 10; i++) /* one captured hello from ten source ports */
        t_send(h, t_client(), d, sizeof d);
    t_settle();
    CHECK_EQ(t_stat(h, "clients"), 4);
    CHECK_EQ(t_stat(h, "dropped_replay"), 6);
}

static void clients_sharing_a_hello_second_are_fine_by_default(void)
{
    THub *h = START("--key-file", KEYFILE());
    uint8_t d[13];
    t_key_hello(KEY, t_unix(), d);
    for (int i = 0; i < 10; i++) /* ten emulators starting in the same second */
        t_send(h, t_client(), d, sizeof d);
    t_settle();
    CHECK_EQ(t_stat(h, "clients"), 10);
}

static void per_client_mac_cap_is_logged_once(void)
{
    THREE("--max-macs-per-client", "2", "--no-rate");
    for (int i = 20; i < 30; i++)
        t_put(h, c, t_frame(BC, i));
    t_settle();
    CHECK_EQ(t_count(t_errtext(h), "--max-macs-per-client"), 1);
    (void)a;
    (void)b;
}

static void key_length_rules(void)
{
    static uint8_t body[1100];
    for (size_t i = 0; i < sizeof body; i++) {
        body[i] = (uint8_t)t_rand(256);
        if (body[i] == '\n' || body[i] == '\r')
            body[i] = 'x';
    }
    body[1024] = '\r';
    body[1025] = '\n';
    THub *h = START("--key-file", t_key(body, 1026, 0600));
    CHECK(strstr(t_errtext(h), "authentication on"));
    body[1024] = 'z';
    body[1025] = 'z';
    CHECK_EQ(RUN("--key-file", t_key(body, 1025, 0600)), 2);
    CHECK_EQ(RUN("--key-file", t_key(body, 1026, 0600)), 2);
}

/* ---- tests: TAP -------------------------------------------------------- */

static void hub_stops_when_the_tap_is_removed(void)
{
    if (access("/dev/net/tun", F_OK) != 0 || geteuid() != 0) {
        printf("  skipped: needs root and /dev/net/tun\n");
        return;
    }
    static const THow plain = {0};
    const char *err = t_path("err");
    int out;
    t_write(err, "", 0);
    pid_t pid = t_spawn(&plain, ARGS("--listen", "127.0.0.1:0", "--tap", "ethhubtest0"), NULL, err, &out, NULL);
    char line[128];
    if (!t_read_line(out, line, sizeof line, 10)) {
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
        close(out);
        printf("  skipped: cannot open a TAP device: %s\n", t_read(err, NULL));
        return;
    }
    int removed = system("ip link delete ethhubtest0"); // NOLINT(cert-env33-c): a fixed command
    int rc = t_wait(pid, 10);
    if (rc < 0) {
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
    }
    close(out);
    CHECK_EQ(removed, 0);
    CHECK_EQ(rc, 1);
    CHECK(strstr(t_read(err, NULL), "TAP device has failed"));
}

/* ---- the runner -------------------------------------------------------- */

#define T(name) {#name, name}
static const struct {
    const char *name;
    void (*run)(void);
} t_tests[] = {
    T(hello_registers_without_traffic),
    T(broadcast_floods_not_to_sender),
    T(multicast_floods),
    T(unicast_to_learned_mac),
    T(unknown_unicast_floods),
    T(mac_moves_between_clients),
    T(dst_on_same_port_not_echoed),
    T(size_limits),
    T(client_ageing),
    T(mac_ageing),
    T(mac_expires_by_its_owners_silence),
    T(client_table_bound),
    T(mac_table_bound),
    T(pcap),
    T(pcap_on_a_full_disk_is_reported),
    T(pcap_that_fills_up_later_ends_with_status_1),
    T(fuzz_does_not_crash),
    T(default_listen_address_is_loopback),
    T(non_loopback_listen_warns),
    T(allow_restricts_who_can_join),
    T(allow_admits_matching_sources),
    T(uplink_joins_other_hub),
    T(the_message_names_the_bad_option),
    T(bad_args),
    T(mac_table_large_and_lru),
    T(mac_eviction_is_least_recently_seen),
    T(mac_pinned_to_live_owner),
    T(mac_move_allowed_after_owner_goes_quiet),
    T(mac_stays_pinned_while_owner_sends_keepalives),
    T(mac_move_allow_option_forms),
    T(frame_rate_limit),
    T(byte_rate_limit),
    T(no_rate),
    T(default_rate_is_generous),
    T(flood_cap_per_client),
    T(flood_cap_global),
    T(flood_cap_off),
    T(full_table_evicts_idle_client),
    T(full_table_keeps_live_clients),
    T(per_ip_client_cap),
    T(per_ip_cap_zero_is_unlimited),
    T(loopback_is_exempt_from_default_per_ip_cap),
    T(per_ip_refusal_is_logged),
    T(key_file_must_be_private_and_long_enough),
    T(keyed_hub_drops_unauthenticated_sources),
    T(keyed_hello_rejects_wrong_key_and_stale_time),
    T(keyed_clients_talk_and_keep_alive),
    T(unkeyed_hub_is_unchanged_by_keyed_hello),
    T(keyed_uplink),
    T(keyed_hub_still_checks_the_allow_list),
    T(mac_table_pressure_cannot_evict_live_owner),
    T(per_client_mac_cap_evicts_only_its_own),
    T(per_client_mac_cap_option),
    T(live_owner_keepalive_keeps_mac_entry),
    T(trunk_can_take_mac_back_and_owns_while_quiet),
    T(flood_budget_heavy_senders_cannot_starve_light_ones),
    T(trunk_is_not_rate_limited),
    T(untrusted_child_hub_is_limited_like_a_client),
    T(keyed_hello_is_acknowledged_with_an_empty_datagram),
    T(keyed_hello_replay_is_refused),
    T(keyed_membership_needs_fresh_hellos),
    T(keyed_uplink_hint_when_peer_has_no_key),
    T(keyed_uplink_no_hint_when_both_have_the_key),
    T(key_file_must_be_a_regular_file),
    T(key_of_one_repeated_byte_is_warned_about),
    T(trunk_cannot_take_a_live_guests_mac),
    T(trunk_mac_flood_cannot_evict_guests),
    T(guests_can_evict_quiet_trunk_entries_but_not_fresh_ones),
    T(trunk_must_be_ip_and_port),
    T(trunk_refused_on_open_listen_without_key),
    T(flood_budget_is_always_charged_to_the_hub),
    T(unkeyed_hub_reaches_keyed_hub_with_connect_key),
    T(connect_key_needs_connect_and_a_good_file),
    T(one_sniffed_hello_cannot_make_many_clients),
    T(clients_sharing_a_hello_second_are_fine_by_default),
    T(per_client_mac_cap_is_logged_once),
    T(key_length_rules),
    T(hub_stops_when_the_tap_is_removed),
};

/* Kills what a failed test left behind. */
static void t_abandon(void)
{
    for (int i = 0; i < 4; i++) {
        if (t_hubs[i].pid) {
            kill(t_hubs[i].pid, SIGKILL);
            waitpid(t_hubs[i].pid, NULL, 0);
            close(t_hubs[i].out);
            t_hubs[i].pid = 0;
        }
    }
    for (int i = 0; i < t_nsocks; i++)
        close(t_socks[i]);
    t_nsocks = 0;
}

/* One test, in a process of its own; its exit status. */
static int t_one(size_t i)
{
    snprintf(t_dir, sizeof t_dir, "/tmp/ethhub-test-XXXXXX");
    if (!mkdtemp(t_dir)) {
        perror("mkdtemp");
        return 1;
    }
    alarm(120); /* a hub that hangs must not hang the run */
    if (setjmp(t_abort) == 0) {
        t_tests[i].run();
        t_finish();
    } else {
        t_failed = 1;
        t_abandon();
    }
    for (int k = 0; k < t_npaths; k++) {
        char extra[160];
        unlink(t_paths[k]);
        snprintf(extra, sizeof extra, "%s.new", t_paths[k]);
        unlink(extra);
    }
    rmdir(t_dir);
    return t_failed;
}

/* Tests spend their time waiting, so several run at once. */
#define T_JOBS 8

static struct {
    pid_t pid;
    size_t test;
    FILE *log;
} t_jobs[T_JOBS];

/* Waits for one test to end and prints what it said; 1 if it failed. */
static int t_reap(void)
{
    int st = 0;
    pid_t pid = wait(&st);
    for (int k = 0; k < T_JOBS; k++) {
        if (pid <= 0 || t_jobs[k].pid != pid)
            continue;
        bool ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
        char text[4096];
        size_t n;
        printf("%s  %s\n", ok ? "PASS" : "FAIL", t_tests[t_jobs[k].test].name);
        if (fseek(t_jobs[k].log, 0, SEEK_SET) == 0) {
            while ((n = fread(text, 1, sizeof text, t_jobs[k].log)) > 0)
                fwrite(text, 1, n, stdout);
        }
        fclose(t_jobs[k].log);
        t_jobs[k].pid = 0;
        return !ok;
    }
    return 1;
}

int main(int argc, char **argv)
{
    int ran = 0, running = 0, failed = 0;
    signal(SIGPIPE, SIG_IGN);
    for (size_t i = 0; i < sizeof t_tests / sizeof t_tests[0]; i++) {
        if (argc > 1 && !strstr(t_tests[i].name, argv[1]))
            continue;
        if (running == T_JOBS) {
            failed += t_reap();
            running--;
        }
        int k = 0;
        while (t_jobs[k].pid)
            k++;
        t_jobs[k].test = i;
        t_jobs[k].log = tmpfile();
        if (!t_jobs[k].log) {
            perror("tmpfile");
            return 1;
        }
        fflush(stdout);
        t_jobs[k].pid = fork();
        if (t_jobs[k].pid == 0) {
            dup2(fileno(t_jobs[k].log), 1);
            exit(t_one(i));
        }
        if (t_jobs[k].pid < 0) {
            perror("fork");
            return 1;
        }
        running++;
        ran++;
    }
    while (running--)
        failed += t_reap();
    printf("%d tests, %d failed\n", ran, failed);
    return ran && !failed ? 0 : 1;
}
