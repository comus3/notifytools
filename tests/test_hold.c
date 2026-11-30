/* hold.c: the hold / release rules with a fake swaync (the cases of the former
 * projects/rice-notify/tests/test_hold.py, one for one). */
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#include "check.h"
#include "hold.h"

struct fake {
    bool dnd;
    char calls[512]; /* "dnd:0 close:5 toast:5 summary:7:a,b" */
};

static void note(struct fake *f, const char *call)
{
    size_t used = strlen(f->calls);
    (void)snprintf(f->calls + used, sizeof f->calls - used, "%s%s", used > 0 ? " " : "", call);
}

static bool f_get_dnd(void *ctx)
{
    return ((struct fake *)ctx)->dnd;
}

static void f_set_dnd(void *ctx, bool on)
{
    struct fake *f = ctx;
    f->dnd = on;
    note(f, on ? "dnd:1" : "dnd:0");
}

static void f_close(void *ctx, long long id)
{
    char call[32];
    (void)snprintf(call, sizeof call, "close:%lld", id);
    note(ctx, call);
}

static void f_toast(void *ctx, const json_t *item)
{
    char call[32];
    (void)snprintf(call, sizeof call, "toast:%lld", (long long)json_integer_value(json_object_get(item, "id")));
    note(ctx, call);
}

static void f_summary(void *ctx, size_t count, const char *const *apps, size_t app_count)
{
    char call[128];
    int used = snprintf(call, sizeof call, "summary:%zu:", count);
    for (size_t i = 0; i < app_count && used > 0 && (size_t)used < sizeof call; i++) {
        used += snprintf(call + used, sizeof call - (size_t)used, "%s%s", i > 0 ? "," : "", apps[i]);
    }
    note(ctx, call);
}

struct rig {
    char tmp[64];
    struct nh_state st;
    struct fake fake;
    struct nh_backend be;
};

static void backend(struct rig *r, struct fake *f, bool dnd)
{
    memset(f, 0, sizeof *f);
    f->dnd = dnd;
    r->be = (struct nh_backend){.ctx = f, .get_dnd = f_get_dnd, .set_dnd = f_set_dnd, .close = f_close,
                                .toast = f_toast, .summary_toast = f_summary};
}

static void rig_init(struct rig *r, bool dnd)
{
    char dir[96];
    memset(r, 0, sizeof *r);
    (void)snprintf(r->tmp, sizeof r->tmp, "/tmp/nh-test-XXXXXX");
    CHECK(mkdtemp(r->tmp) != NULL);
    (void)snprintf(dir, sizeof dir, "%s/rn", r->tmp);
    CHECK(nh_state_init(&r->st, dir));
    backend(r, &r->fake, dnd);
}

static void rig_done(struct rig *r)
{
    char tmp[NH_PATH_MAX + 8];
    (void)unlink(r->st.away);
    (void)unlink(r->st.held);
    (void)unlink(r->st.skip);
    (void)snprintf(tmp, sizeof tmp, "%s.tmp", r->st.away);
    (void)unlink(tmp);
    (void)rmdir(r->st.dir);
    (void)rmdir(r->tmp);
}

static void record(struct rig *r, long long id, const char *app, long long replaces, const char *urgency)
{
    json_t *item = json_pack("{s:I, s:I, s:s, s:s, s:s, s:s, s:s, s:s, s:s}", "id", (json_int_t)id, "replaces",
                             (json_int_t)replaces, "app", app, "desktop", "", "summary", "s", "body", "",
                             "urgency", urgency, "category", "", "time", "");
    CHECK(item != NULL);
    (void)nh_record(&r->st, item);
    json_decref(item);
}

static void set_active(struct rig *r, bool active)
{
    if (active) {
        nh_release(&r->st, &r->be);
    } else {
        nh_hold(&r->st, &r->be);
    }
}

static bool calls_are(const struct rig *r, const char *want)
{
    if (strcmp(r->fake.calls, want) != 0) {
        fprintf(stderr, "calls: \"%s\"\nwant:  \"%s\"\n", r->fake.calls, want);
        return false;
    }
    return true;
}

static void clear_calls(struct rig *r)
{
    r->fake.calls[0] = '\0';
}

static void test_away_and_back(void)
{
    struct rig r;
    rig_init(&r, false);
    set_active(&r, false);
    CHECK(r.fake.dnd);
    CHECK(nh_away(&r.st));
    set_active(&r, true);
    CHECK(!r.fake.dnd);
    CHECK(!nh_away(&r.st));
    rig_done(&r);
}

static void test_away_twice_keeps_the_first_prior_state(void)
{
    struct rig r;
    bool before = false;
    rig_init(&r, true);
    set_active(&r, false);
    set_active(&r, false); /* a second inactive event must not record our own DND as the user's */
    CHECK(nh_read_away(&r.st, &before) && before);
    rig_done(&r);
}

static void test_user_dnd_is_not_clobbered_and_nothing_pops(void)
{
    struct rig r;
    rig_init(&r, true);
    set_active(&r, false);
    record(&r, 1, "a", 0, "Normal");
    clear_calls(&r);
    set_active(&r, true);
    CHECK(r.fake.dnd);
    CHECK(calls_are(&r, ""));
    CHECK(access(r.st.held, F_OK) != 0);
    rig_done(&r);
}

static void test_record_only_while_away(void)
{
    struct rig r;
    rig_init(&r, false);
    record(&r, 1, "a", 0, "Normal"); /* not away: not noted */
    CHECK(access(r.st.held, F_OK) != 0);
    set_active(&r, false);
    record(&r, 2, "a", 0, "Normal");
    clear_calls(&r);
    set_active(&r, true);
    CHECK(calls_are(&r, "dnd:0 close:2 toast:2"));
    rig_done(&r);
}

static void test_missed_ones_repop_in_order_originals_closed_first(void)
{
    struct rig r;
    rig_init(&r, false);
    set_active(&r, false);
    record(&r, 5, "a", 0, "Normal");
    record(&r, 6, "a", 0, "Normal");
    record(&r, 7, "a", 0, "Normal");
    clear_calls(&r);
    set_active(&r, true);
    /* DND is restored before the toasts */
    CHECK(calls_are(&r, "dnd:0 close:5 toast:5 close:6 toast:6 close:7 toast:7"));
    rig_done(&r);
}

static void test_resent_batch_chimes_once(void)
{
    struct rig r;
    rig_init(&r, false);
    set_active(&r, false);
    record(&r, 1, "a", 0, "Normal");
    record(&r, 2, "a", 0, "Normal");
    record(&r, 3, "a", 0, "Normal");
    set_active(&r, true);
    time_t now = time(NULL);
    CHECK(nh_quiet(&r.st, now));
    CHECK(nh_quiet(&r.st, now));
    CHECK(!nh_quiet(&r.st, now));
    CHECK(!nh_quiet(&r.st, now));
    rig_done(&r);
}

static void test_single_resend_has_no_skip(void)
{
    struct rig r;
    rig_init(&r, false);
    set_active(&r, false);
    record(&r, 1, "a", 0, "Normal");
    set_active(&r, true);
    CHECK(!nh_quiet(&r.st, time(NULL)));
    rig_done(&r);
}

static void test_skip_expires(void)
{
    struct rig r;
    struct stat sb;
    rig_init(&r, false);
    nh_write_skip(&r.st, 2);
    CHECK(stat(r.st.skip, &sb) == 0);
    CHECK(!nh_quiet(&r.st, sb.st_mtime + NH_SKIP_TTL + 1));
    CHECK(access(r.st.skip, F_OK) != 0);
    /* nothing to skip is not a file */
    nh_write_skip(&r.st, 0);
    CHECK(access(r.st.skip, F_OK) != 0);
    rig_done(&r);
}

static void test_many_become_one_summary(void)
{
    struct rig r;
    rig_init(&r, false);
    set_active(&r, false);
    for (long long i = 1; i < 8; i++) {
        record(&r, i, i % 2 != 0 ? "b" : "a", 0, "Normal");
    }
    clear_calls(&r);
    set_active(&r, true);
    CHECK(calls_are(&r, "dnd:0 summary:7:a,b"));
    rig_done(&r);
}

static void test_boundary_is_max_repop(void)
{
    struct rig r;
    rig_init(&r, false);
    set_active(&r, false);
    for (long long i = 1; i <= NH_MAX_REPOP; i++) {
        record(&r, i, "a", 0, "Normal");
    }
    clear_calls(&r);
    set_active(&r, true);
    CHECK(calls_are(&r, "dnd:0 close:1 toast:1 close:2 toast:2 close:3 toast:3 close:4 toast:4"));
    rig_done(&r);
}

static void test_critical_is_never_closed_nor_resent(void)
{
    struct rig r;
    rig_init(&r, false);
    set_active(&r, false);
    record(&r, 1, "a", 0, "Critical");
    record(&r, 2, "a", 0, "Normal");
    record(&r, 3, "a", 0, "Critical");
    clear_calls(&r);
    set_active(&r, true);
    CHECK(calls_are(&r, "dnd:0 close:2 toast:2"));
    rig_done(&r);

    /* only criticals: no close, no toast, no skip */
    rig_init(&r, false);
    set_active(&r, false);
    record(&r, 1, "a", 0, "Critical");
    clear_calls(&r);
    set_active(&r, true);
    CHECK(calls_are(&r, "dnd:0"));
    CHECK(!nh_quiet(&r.st, time(NULL)));
    rig_done(&r);
}

static void test_criticals_count_toward_the_summary(void)
{
    struct rig r;
    rig_init(&r, false);
    set_active(&r, false);
    for (long long i = 1; i < 7; i++) {
        record(&r, i, "a", 0, i < 3 ? "Critical" : "Normal");
    }
    clear_calls(&r);
    set_active(&r, true);
    CHECK(calls_are(&r, "dnd:0 summary:6:a"));
    rig_done(&r);
}

static void test_replacement_takes_the_place_of_the_old_one(void)
{
    struct rig r;
    rig_init(&r, false);
    set_active(&r, false);
    record(&r, 1, "a", 0, "Normal");
    record(&r, 2, "a", 0, "Normal");
    record(&r, 9, "a", 1, "Normal"); /* an update of #1 */
    record(&r, 2, "a", 0, "Normal"); /* the same id again */
    clear_calls(&r);
    set_active(&r, true);
    CHECK(calls_are(&r, "dnd:0 close:9 toast:9 close:2 toast:2"));
    rig_done(&r);
}

static void test_release_when_not_away_is_a_noop(void)
{
    struct rig r;
    rig_init(&r, true);
    set_active(&r, true);
    CHECK(calls_are(&r, ""));
    CHECK(r.fake.dnd);
    rig_done(&r);
}

static void test_crashed_daemon_state_is_cleaned_by_the_next_release(void)
{
    struct rig r;
    struct fake second;
    rig_init(&r, false);
    set_active(&r, false);
    backend(&r, &second, true); /* a new daemon (fresh backend, DND still on from before) */
    set_active(&r, true);
    CHECK(!second.dnd);
    rig_done(&r);
}

static void test_damaged_files(void)
{
    /* a held list with garbage lines: the good ones still come back; a damaged `away` is "here" */
    struct rig r;
    rig_init(&r, false);
    set_active(&r, false);
    record(&r, 1, "a", 0, "Normal");
    FILE *f = fopen(r.st.held, "ae");
    CHECK(f != NULL);
    if (f != NULL) {
        fputs("not json\n[1,2]\n\n", f);
        (void)fclose(f);
    }
    record(&r, 2, "a", 0, "Normal");
    clear_calls(&r);
    set_active(&r, true);
    CHECK(calls_are(&r, "dnd:0 close:1 toast:1 close:2 toast:2"));

    f = fopen(r.st.away, "we");
    CHECK(f != NULL);
    if (f != NULL) {
        fputs("{broken", f);
        (void)fclose(f);
    }
    CHECK(!nh_away(&r.st));
    rig_done(&r);
}

static const char *env_full(const char *name)
{
    static const char *const pairs[][2] = {
        {"SWAYNC_ID", "12"}, {"SWAYNC_REPLACES_ID", "3"}, {"SWAYNC_APP_NAME", "Discord"},
        {"SWAYNC_SUMMARY", "x"}, {"SWAYNC_URGENCY", "Critical"}, {"SWAYNC_BODY", "(null)"},
        {"SWAYNC_CATEGORY", "caf\xE9"}, /* Latin-1, not UTF-8 */
    };
    for (size_t i = 0; i < sizeof pairs / sizeof pairs[0]; i++) {
        if (strcmp(name, pairs[i][0]) == 0) {
            return pairs[i][1];
        }
    }
    return NULL;
}

static const char *env_empty(const char *name)
{
    (void)name;
    return NULL;
}

static void test_item_from_env(void)
{
    json_t *it = nh_item_from_env(env_full);
    CHECK(it != NULL);
    CHECK(json_integer_value(json_object_get(it, "id")) == 12);
    CHECK(json_integer_value(json_object_get(it, "replaces")) == 3);
    CHECK(strcmp(json_string_value(json_object_get(it, "app")), "Discord") == 0);
    CHECK(strcmp(json_string_value(json_object_get(it, "urgency")), "Critical") == 0);
    CHECK(strcmp(json_string_value(json_object_get(it, "body")), "") == 0); /* swaync's "(null)" */
    CHECK(strcmp(json_string_value(json_object_get(it, "category")), "caf?") == 0);
    CHECK(strcmp(json_string_value(json_object_get(it, "desktop")), "") == 0);
    json_decref(it);

    it = nh_item_from_env(env_empty);
    CHECK(it != NULL);
    CHECK(json_integer_value(json_object_get(it, "id")) == 0);
    CHECK(strcmp(json_string_value(json_object_get(it, "urgency")), "Normal") == 0);
    json_decref(it);
}

static void test_active_file(void)
{
    char path[] = "/tmp/nh-active-XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    CHECK(nh_read_active_file("/nonexistent/file") == -1);
    CHECK(nh_read_active_file(path) == -1); /* empty */
    CHECK(write(fd, "no\n", 3) == 3);
    CHECK(nh_read_active_file(path) == 0);
    CHECK(ftruncate(fd, 0) == 0 && lseek(fd, 0, SEEK_SET) == 0 && write(fd, " YES ", 5) == 5);
    CHECK(nh_read_active_file(path) == 1);
    CHECK(ftruncate(fd, 0) == 0 && lseek(fd, 0, SEEK_SET) == 0 && write(fd, "maybe", 5) == 5);
    CHECK(nh_read_active_file(path) == -1);
    (void)close(fd);
    (void)unlink(path);
}

int main(void)
{
    test_away_and_back();
    test_away_twice_keeps_the_first_prior_state();
    test_user_dnd_is_not_clobbered_and_nothing_pops();
    test_record_only_while_away();
    test_missed_ones_repop_in_order_originals_closed_first();
    test_resent_batch_chimes_once();
    test_single_resend_has_no_skip();
    test_skip_expires();
    test_many_become_one_summary();
    test_boundary_is_max_repop();
    test_critical_is_never_closed_nor_resent();
    test_criticals_count_toward_the_summary();
    test_replacement_takes_the_place_of_the_old_one();
    test_release_when_not_away_is_a_noop();
    test_crashed_daemon_state_is_cleaned_by_the_next_release();
    test_damaged_files();
    test_item_from_env();
    test_active_file();
    return check_result("test_hold");
}
