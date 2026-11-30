/* hold: notifications held while the user is on another session (rice-notify-hold).
 * The state files and the hold / release rules; swaync itself is behind nh_backend, so the
 * tests run the rules against a fake one.
 *
 * State, in a directory of $XDG_RUNTIME_DIR:
 *   away        {"dnd_before": bool} while held: the user's own Do-Not-Disturb to put back
 *   held.jsonl  what arrived meanwhile, one JSON object per line
 *   skip        how many chimes of a re-sent batch are still to be skipped */
#ifndef NH_HOLD_H
#define NH_HOLD_H

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#include <jansson.h>

#define NH_MAX_REPOP 4 /* up to this many missed ones are shown again; more become one summary */
#define NH_SKIP_TTL 5  /* seconds a skip count stays valid */
#define NH_PATH_MAX 4096

struct nh_state {
    char dir[NH_PATH_MAX];
    char away[NH_PATH_MAX];
    char held[NH_PATH_MAX];
    char skip[NH_PATH_MAX];
};

/* false when the directory's path is too long. */
bool nh_state_init(struct nh_state *st, const char *dir);

/* 1 with *dnd_before set, 0 when not away, (a damaged file counts as not away). */
bool nh_read_away(const struct nh_state *st, bool *dnd_before);
void nh_write_skip(const struct nh_state *st, long n);
/* Consume one skip: true when this notification's chime is to be skipped. */
bool nh_quiet(const struct nh_state *st, time_t now);

/* A notification as swaync's receive hook describes it (SWAYNC_* variables, through getenv_fn):
 * {id, replaces, app, desktop, summary, body, urgency, category, time}. NULL: out of memory. */
json_t *nh_item_from_env(const char *(*getenv_fn)(const char *name));

struct nh_backend {
    void *ctx;
    bool (*get_dnd)(void *ctx);
    void (*set_dnd)(void *ctx, bool on);
    void (*close)(void *ctx, long long id);
    void (*toast)(void *ctx, const json_t *item);
    /* apps: the senders, sorted, each once */
    void (*summary_toast)(void *ctx, size_t count, const char *const *apps, size_t app_count);
};

bool nh_away(const struct nh_state *st);
/* The session went inactive: remember the user's DND, turn DND on. */
void nh_hold(const struct nh_state *st, const struct nh_backend *be);
/* Back: DND as the user had it, then the missed ones (header of rice-notify-hold.c). */
void nh_release(const struct nh_state *st, const struct nh_backend *be);
/* Note a notification; false (nothing noted) when not away. */
bool nh_record(const struct nh_state *st, const json_t *item);

/* "yes" / "no" in a file (tests replace logind with it): 1, 0, or -1 for anything else. */
int nh_read_active_file(const char *path);

#endif
