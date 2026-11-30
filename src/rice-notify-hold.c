/* rice-notify-hold: notifications held while the user is on another session of the same
 * account (a second desktop on another VT), and shown when they come back.
 *
 *   rice-notify-hold daemon    started once by the desktop session, exits with it
 *   rice-notify-hold record    called from swaync's receive hook (examples/swaync-hook.sh):
 *                              notes the notification while away
 *   rice-notify-hold quiet     exit 0 when this chime is one of a re-sent batch's extra ones
 *   rice-notify-hold status    prints "away" / "here" (exit 0 / 1)
 *
 * The truth is logind: the Active property of THIS session (XDG_SESSION_ID of the session the
 * daemon started in). A VT switch by any means flips it. This only ever talks to swaync on
 * the user bus.
 *
 * Away:  the user's DND state is saved, swaync DND goes on (new ones land in the control center
 *        silently), the flag file lets the hook stay quiet, `record` keeps a list of what came.
 * Back:  DND goes back to what the USER had (a DND they set themselves stays on, and then the
 *        missed ones stay in the center: they chose not to be disturbed). With DND off, up to
 *        NH_MAX_REPOP missed ones are shown again as normal toasts in their order (never a
 *        critical one: left as swaync has it, same id, actions and sender link intact) (the
 *        center's copy is closed first, so nothing is doubled; a re-sent toast keeps app,
 *        urgency, category and desktop-entry, but not its actions or icon); more than that: one
 *        toast "N notifications while you were away" (the center's copies stay), a click opens
 *        the center. swaync cannot re-pop a stored notification and its --subscribe stream
 *        carries no content, hence the list from the receive hook and the re-send.
 * State: $XDG_RUNTIME_DIR/rice-notify/{away,held.jsonl,skip} (hold.h). A crashed daemon's `away`
 * is cleaned up by the next one. RICE_NOTIFY_ACTIVE_FILE (tests): a file with yes/no replaces
 * logind. */
#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <systemd/sd-bus.h>

#include "hold.h"
#include "notify.h"

#define POLL_USEC (3 * 1000 * 1000ULL) /* the signal is the fast path, this the safety net */
#define FAKE_POLL_MS 200
#define SWAYNC "org.erikreider.swaync.cc"
#define SWAYNC_PATH "/org/erikreider/swaync/cc"
#define LOGIN "org.freedesktop.login1"
#define SESSION "org.freedesktop.login1.Session"
#define CALL_USEC (5 * 1000 * 1000ULL)
#define SUMMARY_WAIT_S 30.0

static volatile sig_atomic_t stop_requested;

static void on_term(int sig)
{
    (void)sig;
    stop_requested = 1;
}

static void say(const char *message)
{
    fprintf(stderr, "rice-notify-hold: %s\n", message);
}

static void nap_ms(long ms)
{
    struct timespec ts = {.tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000L};
    (void)nanosleep(&ts, NULL);
}

static double monotonic(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0.0;
    }
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* ---- swaync, on the user bus ---- */

static bool be_get_dnd(void *ctx)
{
    sd_bus *bus = ctx;
    sd_bus_message *call = NULL;
    sd_bus_message *reply = NULL;
    int dnd = 0;
    bool ok = bus != NULL && sd_bus_message_new_method_call(bus, &call, SWAYNC, SWAYNC_PATH, SWAYNC, "GetDnd") >= 0
        && sd_bus_call(bus, call, CALL_USEC, NULL, &reply) >= 0 && sd_bus_message_read(reply, "b", &dnd) >= 0;
    sd_bus_message_unref(reply);
    sd_bus_message_unref(call);
    return ok && dnd != 0;
}

static void be_set_dnd(void *ctx, bool on)
{
    sd_bus *bus = ctx;
    if (bus != NULL) {
        (void)sd_bus_call_method(bus, SWAYNC, SWAYNC_PATH, SWAYNC, "SetDnd", NULL, NULL, "b", (int)on);
    }
}

static void be_close(void *ctx, long long id)
{
    sd_bus *bus = ctx;
    if (bus != NULL && id > 0 && id <= UINT32_MAX) {
        (void)sd_bus_call_method(bus, SWAYNC, SWAYNC_PATH, SWAYNC, "CloseNotification", NULL, NULL, "u",
                                 (uint32_t)id);
    }
}

static const char *text_of(const json_t *item, const char *key)
{
    const char *value = json_string_value(json_object_get(item, key));
    return value != NULL ? value : "";
}

static void be_toast(void *ctx, const json_t *item)
{
    sd_bus *bus = ctx;
    const char *urgency = text_of(item, "urgency");
    const char *app = text_of(item, "app");
    const char *desktop = text_of(item, "desktop");
    const char *category = text_of(item, "category");
    const struct nt_note note = {
        .app = app[0] != '\0' ? app : "Notification",
        .icon = "",
        .summary = text_of(item, "summary"),
        .body = text_of(item, "body"),
        .actions = NULL,
        .desktop_entry = desktop[0] != '\0' ? desktop : NULL,
        .category = category[0] != '\0' ? category : NULL,
        .urgency = strcmp(urgency, "Low") == 0 ? 0 : strcmp(urgency, "Critical") == 0 ? 2 : 1,
        .timeout_ms = -1,
    };
    if (bus != NULL) {
        (void)nt_notify_on(bus, &note, NULL);
    }
    nap_ms(150); /* their order on screen is the order they came in */
}

struct summary_wait {
    uint32_t id;
    bool done;
    bool open;
};

static int on_action(sd_bus_message *m, void *userdata, sd_bus_error *ret_error)
{
    struct summary_wait *w = userdata;
    uint32_t id = 0;
    const char *key = NULL;
    (void)ret_error;
    if (sd_bus_message_read(m, "us", &id, &key) >= 0 && id == w->id) {
        w->done = true;
        w->open = strcmp(key, "default") == 0;
    }
    return 0;
}

static int on_closed(sd_bus_message *m, void *userdata, sd_bus_error *ret_error)
{
    struct summary_wait *w = userdata;
    uint32_t id = 0;
    (void)ret_error;
    if (sd_bus_message_read(m, "u", &id) >= 0 && id == w->id) {
        w->done = true;
    }
    return 0;
}

/* The summary toast and its click, in a child of its own: the daemon goes on watching the
 * session while the toast waits for the user (up to SUMMARY_WAIT_S). */
static void be_summary_toast(void *ctx, size_t count, const char *const *apps, size_t app_count)
{
    (void)ctx;
    char summary[96];
    char body[1024] = "";
    (void)snprintf(summary, sizeof summary, "%zu notifications while you were away", count);
    size_t used = 0;
    for (size_t i = 0; i < app_count && i < 6; i++) {
        int n = snprintf(body + used, sizeof body - used, "%s%s", i > 0 ? ", " : "", apps[i]);
        if (n < 0 || (size_t)n >= sizeof body - used) {
            body[used] = '\0';
            break;
        }
        used += (size_t)n;
    }
    if (app_count > 6 && sizeof body - used > 10) {
        (void)snprintf(body + used, sizeof body - used, " and more");
    }
    pid_t child = fork();
    if (child != 0) {
        return; /* the daemon (or no child could be made: no summary this time) */
    }
    static const char *const actions[] = {"default", "Open the notification center", NULL};
    const struct nt_note note = {
        .app = "Notifications", .icon = "", .summary = summary, .body = body, .actions = actions,
        .desktop_entry = NULL, .category = NULL, .urgency = 1, .timeout_ms = 15000,
    };
    struct summary_wait wait = {0, false, false};
    sd_bus *bus = NULL;
    bool ok = sd_bus_open_user(&bus) >= 0
        && sd_bus_match_signal(bus, NULL, NULL, "/org/freedesktop/Notifications", "org.freedesktop.Notifications",
                               "ActionInvoked", on_action, &wait) >= 0
        && sd_bus_match_signal(bus, NULL, NULL, "/org/freedesktop/Notifications", "org.freedesktop.Notifications",
                               "NotificationClosed", on_closed, &wait) >= 0
        && nt_notify_on(bus, &note, &wait.id);
    double deadline = monotonic() + SUMMARY_WAIT_S;
    while (ok && !wait.done && monotonic() < deadline) {
        int r = sd_bus_process(bus, NULL);
        if (r < 0) {
            break;
        }
        if (r == 0 && sd_bus_wait(bus, 500 * 1000ULL) < 0) {
            break;
        }
    }
    if (ok && wait.open) {
        (void)sd_bus_call_method(bus, SWAYNC, SWAYNC_PATH, SWAYNC, "SetVisibility", NULL, NULL, "b", 1);
    }
    sd_bus_flush_close_unref(bus);
    _exit(0);
}

/* ---- the daemon ---- */

struct daemon {
    struct nh_state state;
    struct nh_backend backend;
    int last; /* -1 unknown, 0 inactive, 1 active */
};

static void apply(struct daemon *d, int active)
{
    if (active < 0 || active == d->last) {
        return;
    }
    d->last = active;
    say(active ? "active: notifications released" : "inactive: notifications held");
    if (active) {
        nh_release(&d->state, &d->backend);
    } else {
        nh_hold(&d->state, &d->backend);
    }
}

static void finish(struct daemon *d)
{
    if (nh_away(&d->state)) {
        nh_release(&d->state, &d->backend);
    }
}

/* 1 / 0, -1 when logind did not answer this time, -2 when the session is gone. */
static int session_active(sd_bus *system, const char *path)
{
    sd_bus_error error = SD_BUS_ERROR_NULL;
    int active = 0;
    int r = sd_bus_get_property_trivial(system, LOGIN, path, SESSION, "Active", &error, 'b', &active);
    int result = r >= 0 ? (active != 0 ? 1 : 0) : -1;
    if (r < 0 && (sd_bus_error_has_name(&error, SD_BUS_ERROR_UNKNOWN_OBJECT)
                  || sd_bus_error_has_name(&error, "org.freedesktop.login1.NoSuchSession"))) {
        result = -2;
    }
    sd_bus_error_free(&error);
    return result;
}

static int on_session_changed(sd_bus_message *m, void *userdata, sd_bus_error *ret_error)
{
    bool *changed = userdata;
    (void)m;
    (void)ret_error;
    *changed = true;
    return 0;
}

static int run_daemon(struct daemon *d)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    (void)sigemptyset(&sa.sa_mask);
    sa.sa_handler = on_term; /* no SA_RESTART: the waits must wake */
    (void)sigaction(SIGTERM, &sa, NULL);
    (void)sigaction(SIGINT, &sa, NULL);
    sa.sa_handler = SIG_IGN; /* the summary toast's child is nobody's to wait for */
    sa.sa_flags = SA_NOCLDWAIT;
    (void)sigaction(SIGCHLD, &sa, NULL);

    const char *fake = getenv("RICE_NOTIFY_ACTIVE_FILE");
    if (fake != NULL && fake[0] != '\0') {
        while (!stop_requested) {
            apply(d, nh_read_active_file(fake));
            nap_ms(FAKE_POLL_MS);
        }
        finish(d);
        return 0;
    }

    const char *sid = getenv("XDG_SESSION_ID");
    if (sid == NULL || sid[0] == '\0') {
        say("no XDG_SESSION_ID: notifications are never held");
        return 1;
    }
    sd_bus *system = NULL;
    sd_bus_message *reply = NULL;
    const char *found = NULL;
    char path[256] = "";
    bool changed = true; /* first turn: read the property */
    if (sd_bus_open_system(&system) < 0
        || sd_bus_call_method(system, LOGIN, "/org/freedesktop/login1", "org.freedesktop.login1.Manager",
                              "GetSession", NULL, &reply, "s", sid) < 0
        || sd_bus_message_read(reply, "o", &found) < 0 || snprintf(path, sizeof path, "%s", found) >= (int)sizeof path
        || sd_bus_match_signal(system, NULL, LOGIN, path, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                               on_session_changed, &changed) < 0) {
        say("cannot reach logind");
        sd_bus_message_unref(reply);
        sd_bus_flush_close_unref(system);
        return 1;
    }
    sd_bus_message_unref(reply);

    double next_poll = 0.0;
    int status = 0;
    while (!stop_requested) {
        int r = sd_bus_process(system, NULL);
        if (r < 0) {
            say("lost the system bus: leaving");
            status = 1;
            break;
        }
        if (r > 0) {
            continue; /* more to read before looking */
        }
        double now = monotonic();
        if (changed || now >= next_poll) {
            changed = false;
            next_poll = now + (double)POLL_USEC / 1e6;
            int active = session_active(system, path);
            if (active == -2) {
                say("the session is gone: leaving");
                break;
            }
            apply(d, active);
            continue;
        }
        r = sd_bus_wait(system, POLL_USEC);
        if (r < 0 && r != -EINTR) {
            say("lost the system bus: leaving");
            status = 1;
            break;
        }
    }
    finish(d);
    sd_bus_flush_close_unref(system);
    return status;
}

static const char *env_lookup(const char *name)
{
    return getenv(name);
}

int main(int argc, char **argv)
{
    static struct daemon d;
    const char *command = argc > 1 ? argv[1] : "";
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    char dir[NH_PATH_MAX];
    int n = (runtime != NULL && runtime[0] != '\0') ? snprintf(dir, sizeof dir, "%s/rice-notify", runtime)
                                                   : snprintf(dir, sizeof dir, "/run/user/%ld/rice-notify", (long)getuid());
    if (n < 0 || (size_t)n >= sizeof dir || !nh_state_init(&d.state, dir)) {
        say("XDG_RUNTIME_DIR is not usable");
        return 2;
    }
    if (strcmp(command, "quiet") == 0) { /* exit 0: skip this chime (one of a re-sent batch) */
        return nh_quiet(&d.state, time(NULL)) ? 0 : 1;
    }
    if (strcmp(command, "status") == 0) {
        bool away = nh_away(&d.state);
        puts(away ? "away" : "here");
        return away ? 0 : 1;
    }
    if (strcmp(command, "record") == 0) {
        json_t *item = nh_item_from_env(env_lookup);
        if (item != NULL) {
            (void)nh_record(&d.state, item);
        }
        json_decref(item);
        return 0; /* a hook never fails: swaync would notify about it */
    }
    if (strcmp(command, "daemon") == 0) {
        sd_bus *user = NULL;
        if (sd_bus_open_user(&user) < 0) {
            user = NULL; /* no swaync to talk to: every backend call is then a no-op */
        }
        d.backend = (struct nh_backend){.ctx = user, .get_dnd = be_get_dnd, .set_dnd = be_set_dnd, .close = be_close,
                                        .toast = be_toast, .summary_toast = be_summary_toast};
        d.last = -1;
        int status = run_daemon(&d);
        sd_bus_flush_close_unref(user);
        return status;
    }
    fprintf(stderr, "usage: rice-notify-hold daemon | record | quiet | status\n");
    return 2;
}
