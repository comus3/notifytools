/* session.c: claude-notify's one-notification-per-session rules, with a fake server. */
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "check.h"
#include "session.h"

/* ---- pure pieces ---- */

static void test_sid(void)
{
    CHECK(cn_sid_ok("37346c67-683d-425f-b7cc-c1810f0db7c4"));
    CHECK(cn_sid_ok("a"));
    CHECK(cn_sid_ok("A.b_c-9"));
    CHECK(!cn_sid_ok(NULL));
    CHECK(!cn_sid_ok(""));
    CHECK(!cn_sid_ok("."));
    CHECK(!cn_sid_ok(".."));
    CHECK(!cn_sid_ok(".hidden"));
    CHECK(!cn_sid_ok("../etc/passwd"));
    CHECK(!cn_sid_ok("a/b"));
    CHECK(!cn_sid_ok("a b"));
    CHECK(!cn_sid_ok("a\nb"));
    CHECK(!cn_sid_ok("\xC3\xA9t\xC3\xA9"));
    char longest[CN_SID_MAX + 2];
    memset(longest, 'x', sizeof longest);
    longest[CN_SID_MAX] = '\0';
    CHECK(cn_sid_ok(longest));
    longest[CN_SID_MAX] = 'x';
    longest[CN_SID_MAX + 1] = '\0';
    CHECK(!cn_sid_ok(longest)); /* one too long */
}

static void test_parse(void)
{
    struct cn_state st;
    CHECK(cn_state_parse("7 42\n", &st) && st.seq == 7 && st.id == 42);
    CHECK(cn_state_parse("0 0", &st) && st.seq == 0 && st.id == 0);
    CHECK(cn_state_parse("18446744073709551615 4294967295\n", &st) && st.id == 4294967295U);
    st = (struct cn_state){.seq = 9, .id = 9};
    CHECK(!cn_state_parse("", &st) && st.seq == 0 && st.id == 0);
    CHECK(!cn_state_parse(NULL, &st) && st.seq == 0);
    CHECK(!cn_state_parse("garbage", &st));
    CHECK(!cn_state_parse("7", &st));
    CHECK(!cn_state_parse("7 ", &st));
    CHECK(!cn_state_parse(" 7 42", &st));
    CHECK(!cn_state_parse("-7 42", &st));
    CHECK(!cn_state_parse("7 -42", &st));
    CHECK(!cn_state_parse("7 4294967296", &st) && st.id == 0); /* id is 32 bits */
    CHECK(!cn_state_parse("18446744073709551616 1", &st));   /* seq overflows */
    CHECK(!cn_state_parse("7 42\n\n", &st));
    CHECK(!cn_state_parse("7 42 x", &st));
    CHECK(!cn_state_parse("7  42", &st));
}

static void test_owned(void)
{
    CHECK(cn_owned_name("abc.state"));
    CHECK(cn_owned_name("37346c67-683d.state"));
    CHECK(cn_owned_name("abc.state.1234.tmp"));
    CHECK(cn_owned_name("a.b.state"));
    CHECK(!cn_owned_name(".state"));
    CHECK(!cn_owned_name("..state"));
    CHECK(!cn_owned_name("abc"));
    CHECK(!cn_owned_name("abc.state.tmp"));
    CHECK(!cn_owned_name("abc.state..tmp"));
    CHECK(!cn_owned_name("abc.state.12x.tmp"));
    CHECK(!cn_owned_name("abc.1234.tmp"));
    CHECK(!cn_owned_name("a b.state"));
    CHECK(!cn_owned_name("notes.txt"));
    CHECK(!cn_owned_name(""));
}

static void test_delay(void)
{
    CHECK(cn_delay_ms(NULL) == CN_ASK_DELAY_MS);
    CHECK(cn_delay_ms("") == CN_ASK_DELAY_MS);
    CHECK(cn_delay_ms("0") == 0);
    CHECK(cn_delay_ms("250") == 250);
    CHECK(cn_delay_ms("600000") == 600000);
    CHECK(cn_delay_ms("600001") == CN_ASK_DELAY_MS);
    CHECK(cn_delay_ms("-5") == CN_ASK_DELAY_MS);
    CHECK(cn_delay_ms(" 5") == CN_ASK_DELAY_MS);
    CHECK(cn_delay_ms("5s") == CN_ASK_DELAY_MS);
    CHECK(cn_delay_ms("99999999999999999999999") == CN_ASK_DELAY_MS);
}

static void test_moved(void)
{
    CHECK(!cn_transcript_moved(true, 100, true, 100));
    CHECK(cn_transcript_moved(true, 100, true, 250)); /* grew: answered */
    CHECK(cn_transcript_moved(true, 100, true, 50));  /* rewritten: moved on too */
    CHECK(!cn_transcript_moved(false, 0, true, 250)); /* unknown: prove nothing, post */
    CHECK(!cn_transcript_moved(true, 100, false, 0));
    CHECK(!cn_transcript_moved(false, 0, false, 0));
}

/* ---- the rig: a temporary runtime directory and a fake notification server ---- */

struct fake {
    char calls[512];     /* "post:0=1 sleep:75 post:1=1" */
    uint32_t next_id;
    bool fail;
    /* during the n-th sleep (1-based), do this */
    int act_on_sleep;
    void (*act)(struct fake *f);
    char transcript[160];
    char runtime[96];
    const char *sid;
    int sleeps;
};

static void note(struct fake *f, const char *call)
{
    size_t used = strlen(f->calls);
    (void)snprintf(f->calls + used, sizeof f->calls - used, "%s%s", used > 0 ? " " : "", call);
}

static bool f_post(void *ctx, uint32_t replaces_id, uint32_t *id)
{
    struct fake *f = ctx;
    char call[48];
    if (f->fail) {
        note(f, "post:fail");
        return false;
    }
    /* like a real server: replacing keeps the id, else a fresh one */
    *id = replaces_id != 0 ? replaces_id : ++f->next_id;
    (void)snprintf(call, sizeof call, "post:%u=%u", (unsigned)replaces_id, (unsigned)*id);
    note(f, call);
    return true;
}

static void f_sleep(void *ctx, long ms)
{
    struct fake *f = ctx;
    char call[32];
    (void)snprintf(call, sizeof call, "sleep:%ld", ms);
    note(f, call);
    f->sleeps++;
    if (f->act != NULL && f->sleeps == f->act_on_sleep) {
        f->act(f);
    }
}

static const struct cn_backend *backend(struct fake *f)
{
    static struct cn_backend be;
    be = (struct cn_backend){.ctx = f, .post = f_post, .sleep_ms = f_sleep};
    return &be;
}

static void append(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK(write(fd, text, strlen(text)) == (ssize_t)strlen(text));
        (void)close(fd);
    }
}

static void rig_init(struct fake *f, const char *sid)
{
    memset(f, 0, sizeof *f);
    (void)snprintf(f->runtime, sizeof f->runtime, "/tmp/cn-test-XXXXXX");
    CHECK(mkdtemp(f->runtime) != NULL);
    (void)snprintf(f->transcript, sizeof f->transcript, "%s/t.jsonl", f->runtime);
    append(f->transcript, "{\"type\":\"assistant\"}\n");
    f->sid = sid;
}

static struct cn_opts opts_of(const struct fake *f, long delay)
{
    return (struct cn_opts){.runtime_dir = f->runtime, .session_id = f->sid, .transcript = f->transcript,
                            .ask_delay_ms = delay, .now = time(NULL)};
}

static void state_path(const struct fake *f, const char *sid, char *out, size_t len)
{
    (void)snprintf(out, len, "%s/claude-notify/%s.state", f->runtime, sid);
}

static void rig_done(struct fake *f)
{
    char path[256];
    (void)unlink(f->transcript);
    if (cn_sid_ok(f->sid)) {
        state_path(f, f->sid, path, sizeof path);
        (void)unlink(path);
    }
    (void)snprintf(path, sizeof path, "%s/claude-notify", f->runtime);
    (void)rmdir(path);
    (void)rmdir(f->runtime);
}

static bool calls_are(const struct fake *f, const char *want)
{
    if (strcmp(f->calls, want) != 0) {
        fprintf(stderr, "calls: \"%s\"\nwant:  \"%s\"\n", f->calls, want);
        return false;
    }
    return true;
}

static bool state_is(const struct fake *f, const char *want)
{
    char path[256];
    char text[64] = "";
    state_path(f, f->sid, path, sizeof path);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        ssize_t n = read(fd, text, sizeof text - 1);
        text[n > 0 ? n : 0] = '\0';
        (void)close(fd);
    }
    if (strcmp(text, want) != 0) {
        fprintf(stderr, "state: \"%s\"\nwant:  \"%s\"\n", text, want);
        return false;
    }
    return true;
}

/* ---- the rules ---- */

static void test_state_round_trip(void)
{
    struct fake f;
    rig_init(&f, "sess-1");
    struct cn_store store;
    CHECK(cn_store_open(&store, f.runtime, f.sid));
    struct cn_state st = {.seq = 3, .id = 77};
    CHECK(cn_lock(&store));
    CHECK(cn_state_write(&store, &st));
    struct cn_state back;
    cn_state_read(&store, &back);
    CHECK(back.seq == 3 && back.id == 77);
    cn_unlock(&store);
    CHECK(state_is(&f, "3 77\n"));

    /* modes: directory 0700, file 0600, no temp file left */
    char path[256];
    struct stat sb;
    (void)snprintf(path, sizeof path, "%s/claude-notify", f.runtime);
    CHECK(stat(path, &sb) == 0 && (sb.st_mode & 0777) == 0700);
    state_path(&f, f.sid, path, sizeof path);
    CHECK(stat(path, &sb) == 0 && (sb.st_mode & 0777) == 0600);
    char tmp[300];
    (void)snprintf(tmp, sizeof tmp, "%s.%ld.tmp", path, (long)getpid());
    CHECK(access(tmp, F_OK) != 0);

    /* missing, empty, garbage: all "0 0" */
    CHECK(unlink(path) == 0);
    cn_state_read(&store, &back);
    CHECK(back.seq == 0 && back.id == 0);
    append(path, "");
    cn_state_read(&store, &back);
    CHECK(back.seq == 0 && back.id == 0);
    append(path, "\x01\xFFnot a state at all, and a rather long line of it too");
    cn_state_read(&store, &back);
    CHECK(back.seq == 0 && back.id == 0);
    cn_store_close(&store);
    CHECK(unlink(path) == 0);
    rig_done(&f);
}

static void test_store_refuses(void)
{
    struct fake f;
    rig_init(&f, "x");
    struct cn_store store;
    CHECK(!cn_store_open(&store, NULL, "x") && store.dirfd == -1);
    CHECK(!cn_store_open(&store, "relative", "x") && store.dirfd == -1);
    CHECK(!cn_store_open(&store, f.runtime, "../x") && store.dirfd == -1);
    CHECK(!cn_store_open(&store, f.runtime, NULL) && store.dirfd == -1);
    /* a directory others can read is not ours to trust */
    char path[256];
    (void)snprintf(path, sizeof path, "%s/claude-notify", f.runtime);
    CHECK(mkdir(path, 0700) == 0 && chmod(path, 0755) == 0);
    CHECK(!cn_store_open(&store, f.runtime, "x") && store.dirfd == -1);
    CHECK(chmod(path, 0700) == 0);
    CHECK(cn_store_open(&store, f.runtime, "x"));
    cn_store_close(&store);
    rig_done(&f);
}

static void test_stop_replaces(void)
{
    struct fake f;
    rig_init(&f, "s1");
    struct cn_opts o = opts_of(&f, 40);
    CHECK(cn_run(CN_STOP, &o, backend(&f)) == CN_POSTED);
    CHECK(cn_run(CN_STOP, &o, backend(&f)) == CN_POSTED);
    /* the first is new, the second replaces it; nothing sleeps */
    CHECK(calls_are(&f, "post:0=1 post:1=1"));
    CHECK(state_is(&f, "2 1\n"));
    rig_done(&f);
}

static void test_ask_then_stop(void)
{
    struct fake f;
    rig_init(&f, "s2");
    struct cn_opts o = opts_of(&f, 40);
    /* the "asks" waits (10 settle + 30), the transcript is still, it is posted */
    CHECK(cn_run(CN_ASK, &o, backend(&f)) == CN_POSTED);
    CHECK(calls_are(&f, "sleep:10 sleep:30 post:0=1"));
    /* "finished" replaces it instead of stacking */
    CHECK(cn_run(CN_STOP, &o, backend(&f)) == CN_POSTED);
    CHECK(calls_are(&f, "sleep:10 sleep:30 post:0=1 post:1=1"));
    CHECK(state_is(&f, "2 1\n"));
    rig_done(&f);
}

static void grow(struct fake *f)
{
    append(f->transcript, "{\"type\":\"user\",\"tool_result\":\"approved\"}\n");
}

static void test_ask_answered(void)
{
    struct fake f;
    rig_init(&f, "s3");
    struct cn_opts o = opts_of(&f, 40);
    f.act_on_sleep = 2; /* the user answers during the wait */
    f.act = grow;
    CHECK(cn_run(CN_ASK, &o, backend(&f)) == CN_DROP_ANSWERED);
    CHECK(calls_are(&f, "sleep:10 sleep:30"));
    CHECK(state_is(&f, "1 0\n")); /* the event is recorded, nothing posted */
    rig_done(&f);
}

static void test_ask_growth_before_baseline(void)
{
    /* a write landing in the settle time (the asking line itself) does not count */
    struct fake f;
    rig_init(&f, "s4");
    struct cn_opts o = opts_of(&f, 40);
    f.act_on_sleep = 1;
    f.act = grow;
    CHECK(cn_run(CN_ASK, &o, backend(&f)) == CN_POSTED);
    rig_done(&f);
}

static struct fake *overtaker;
static void stop_meanwhile(struct fake *f)
{
    struct cn_opts o = opts_of(f, 40);
    CHECK(cn_run(CN_STOP, &o, backend(f)) == CN_POSTED);
    overtaker = f;
}

static void test_ask_overtaken(void)
{
    struct fake f;
    rig_init(&f, "s5");
    struct cn_opts o = opts_of(&f, 40);
    f.act_on_sleep = 2; /* "finished" arrives while the "asks" waits; no transcript change */
    f.act = stop_meanwhile;
    CHECK(cn_run(CN_ASK, &o, backend(&f)) == CN_DROP_OVERTAKEN);
    CHECK(overtaker == &f);
    CHECK(calls_are(&f, "sleep:10 sleep:30 post:0=1"));
    CHECK(state_is(&f, "2 1\n"));
    rig_done(&f);
}

static void test_ask_no_transcript(void)
{
    struct fake f;
    rig_init(&f, "s6");
    struct cn_opts o = opts_of(&f, 40);
    o.transcript = NULL;
    CHECK(cn_run(CN_ASK, &o, backend(&f)) == CN_POSTED);
    CHECK(calls_are(&f, "sleep:10 sleep:30 post:0=1"));
    o.transcript = "/nonexistent/transcript.jsonl";
    CHECK(cn_run(CN_ASK, &o, backend(&f)) == CN_POSTED);
    CHECK(calls_are(&f, "sleep:10 sleep:30 post:0=1 sleep:10 sleep:30 post:1=1"));
    rig_done(&f);
}

static void test_ask_delay_zero(void)
{
    struct fake f;
    rig_init(&f, "s7");
    struct cn_opts o = opts_of(&f, 0);
    CHECK(cn_run(CN_ASK, &o, backend(&f)) == CN_POSTED);
    CHECK(cn_run(CN_ASK, &o, backend(&f)) == CN_POSTED);
    CHECK(calls_are(&f, "post:0=1 post:1=1")); /* at once, still one notification */
    CHECK(state_is(&f, "2 1\n"));
    rig_done(&f);
}

static void test_ask_default_delay(void)
{
    struct fake f;
    rig_init(&f, "s7b");
    struct cn_opts o = opts_of(&f, cn_delay_ms(NULL));
    CHECK(cn_run(CN_ASK, &o, backend(&f)) == CN_POSTED);
    CHECK(calls_are(&f, "sleep:300 sleep:3700 post:0=1"));
    rig_done(&f);
}

static void test_no_state_old_behaviour(void)
{
    struct fake f;
    rig_init(&f, NULL);
    struct cn_opts o = opts_of(&f, 40);
    /* no session id: at once, a new notification each time, nothing written */
    CHECK(cn_run(CN_ASK, &o, backend(&f)) == CN_POSTED);
    CHECK(cn_run(CN_STOP, &o, backend(&f)) == CN_POSTED);
    CHECK(calls_are(&f, "post:0=1 post:0=2"));
    char path[256];
    (void)snprintf(path, sizeof path, "%s/claude-notify", f.runtime);
    CHECK(access(path, F_OK) != 0);
    /* an unsafe one is the same as none */
    f.sid = "../../evil";
    CHECK(cn_run(CN_STOP, &o, backend(&f)) == CN_POSTED);
    CHECK(access(path, F_OK) != 0);
    /* no runtime directory */
    f.sid = "s8";
    o.session_id = f.sid;
    o.runtime_dir = NULL;
    CHECK(cn_run(CN_STOP, &o, backend(&f)) == CN_POSTED);
    CHECK(calls_are(&f, "post:0=1 post:0=2 post:0=3 post:0=4"));
    f.sid = NULL;
    rig_done(&f);
}

static void test_failure(void)
{
    struct fake f;
    rig_init(&f, "s9");
    struct cn_opts o = opts_of(&f, 0);
    f.fail = true;
    CHECK(cn_run(CN_STOP, &o, backend(&f)) == CN_FAILED);
    CHECK(state_is(&f, "1 0\n")); /* the event counts, the id stays */
    f.fail = false;
    CHECK(cn_run(CN_STOP, &o, backend(&f)) == CN_POSTED);
    CHECK(state_is(&f, "2 1\n"));
    rig_done(&f);
}

static void test_sessions_apart(void)
{
    struct fake f;
    rig_init(&f, "A");
    struct cn_opts o = opts_of(&f, 0);
    CHECK(cn_run(CN_STOP, &o, backend(&f)) == CN_POSTED);
    o.session_id = "B";
    CHECK(cn_run(CN_STOP, &o, backend(&f)) == CN_POSTED);
    o.session_id = "A";
    CHECK(cn_run(CN_STOP, &o, backend(&f)) == CN_POSTED);
    CHECK(calls_are(&f, "post:0=1 post:0=2 post:1=1"));
    char path[256];
    state_path(&f, "B", path, sizeof path);
    CHECK(unlink(path) == 0);
    rig_done(&f);
}

static void touch_old(const char *path, time_t when)
{
    append(path, "1 1\n");
    struct timeval times[2] = {{.tv_sec = when, .tv_usec = 0}, {.tv_sec = when, .tv_usec = 0}};
    CHECK(utimes(path, times) == 0);
}

static void test_sweep(void)
{
    struct fake f;
    rig_init(&f, "fresh");
    struct cn_opts o = opts_of(&f, 0);
    CHECK(cn_run(CN_STOP, &o, backend(&f)) == CN_POSTED); /* creates the directory */
    time_t old = time(NULL) - CN_STATE_MAX_AGE - 60;
    char dir[160];
    char stale[256];
    char stale_tmp[256];
    char foreign[256];
    char young[256];
    (void)snprintf(dir, sizeof dir, "%s/claude-notify", f.runtime);
    (void)snprintf(stale, sizeof stale, "%s/gone.state", dir);
    (void)snprintf(stale_tmp, sizeof stale_tmp, "%s/gone.state.99.tmp", dir);
    (void)snprintf(foreign, sizeof foreign, "%s/notes.txt", dir);
    (void)snprintf(young, sizeof young, "%s/young.state", dir);
    touch_old(stale, old);
    touch_old(stale_tmp, old);
    touch_old(foreign, old);
    touch_old(young, time(NULL) - 60);
    CHECK(cn_run(CN_STOP, &o, backend(&f)) == CN_POSTED); /* sweeps on its way */
    CHECK(access(stale, F_OK) != 0);
    CHECK(access(stale_tmp, F_OK) != 0);
    CHECK(access(foreign, F_OK) == 0); /* not ours: untouched */
    CHECK(access(young, F_OK) == 0);
    CHECK(state_is(&f, "2 1\n"));
    CHECK(unlink(foreign) == 0);
    CHECK(unlink(young) == 0);
    rig_done(&f);
}

int main(void)
{
    test_sid();
    test_parse();
    test_owned();
    test_delay();
    test_moved();
    test_state_round_trip();
    test_store_refuses();
    test_stop_replaces();
    test_ask_then_stop();
    test_ask_answered();
    test_ask_growth_before_baseline();
    test_ask_overtaken();
    test_ask_no_transcript();
    test_ask_delay_zero();
    test_ask_default_delay();
    test_no_state_old_behaviour();
    test_failure();
    test_sessions_apart();
    test_sweep();
    return check_result("test_session");
}
