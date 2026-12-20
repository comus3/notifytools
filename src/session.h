/* session: one live claude-notify notification per Claude Code session.
 *
 * State, in $XDG_RUNTIME_DIR/claude-notify/ (directory 0700, files 0600), one file per
 * session, "<session_id>.state", holding "SEQ ID\n":
 *   SEQ  how many hook events of that session were recorded (a newer event bumps it, so a
 *        "Claude asks" still waiting can tell it was overtaken)
 *   ID   the id of the last notification posted for that session; the next one replaces it
 * Every read-modify-write runs under flock() on the directory and is written beside the file
 * first, then renamed over it. A missing, empty or damaged file counts as "0 0".
 *
 * The rules (cn_run):
 *   stop   record the event, then post at once, replacing the session's last notification.
 *   ask    record the event, wait (CN_ASK_DELAY_MS, CLAUDE_NOTIFY_ASK_DELAY_MS), then post only
 *          if the transcript did not change meanwhile (the prompt was answered at the keyboard
 *          or approved automatically: nothing to ask any more) and no newer event of the session
 *          was recorded (a "finished" or a newer "asks" took over).
 *   No usable session id or runtime directory: post at once, replacing nothing, as 0.1.0 did.
 * The notification server itself is behind cn_backend, so the tests run the rules with a fake. */
#ifndef CN_SESSION_H
#define CN_SESSION_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#define CN_SID_MAX 128               /* longest session id accepted as a file name */
#define CN_ASK_DELAY_MS 4000L        /* default wait before a "Claude asks" is posted */
#define CN_ASK_DELAY_MAX_MS 600000L  /* a larger value counts as garbage: the default */
#define CN_SETTLE_MAX_MS 300L        /* the transcript baseline is taken this long in (see cn_run) */
#define CN_STATE_MAX_AGE (24 * 60 * 60) /* state files older than this are swept */

struct cn_state {
    uint64_t seq;
    uint32_t id;
};

/* A session id usable as a file name: 1..CN_SID_MAX characters of [A-Za-z0-9._-], not
 * starting with a dot. */
bool cn_sid_ok(const char *sid);

/* "SEQ ID\n" -> *st. false (and *st zeroed) on anything else. */
bool cn_state_parse(const char *text, struct cn_state *st);

/* A file name the sweep may remove: "<sid>.state" or "<sid>.state.<digits>.tmp". */
bool cn_owned_name(const char *name);

/* CLAUDE_NOTIFY_ASK_DELAY_MS: decimal milliseconds, 0..CN_ASK_DELAY_MAX_MS. NULL, empty or
 * garbage: CN_ASK_DELAY_MS. */
long cn_delay_ms(const char *text);

/* The state of one session, open. */
struct cn_store {
    int dirfd; /* -1: no state, behave as 0.1.0 */
    char name[CN_SID_MAX + 8]; /* "<sid>.state" */
};

/* Open (create) <runtime_dir>/claude-notify for that session. false, with st->dirfd = -1, when
 * runtime_dir or sid is unusable, or the directory is not a 0700 directory of ours. */
bool cn_store_open(struct cn_store *store, const char *runtime_dir, const char *sid);
void cn_store_close(struct cn_store *store);
/* Under the store's lock (cn_lock / cn_unlock). */
bool cn_lock(const struct cn_store *store);
void cn_unlock(const struct cn_store *store);
void cn_state_read(const struct cn_store *store, struct cn_state *st);
bool cn_state_write(const struct cn_store *store, const struct cn_state *st);
/* Remove our own state files older than max_age seconds (by mtime). Returns how many. */
int cn_sweep(const struct cn_store *store, time_t now, long max_age);

/* Was the "asks" answered meanwhile? Only a known size before and after counts: a transcript
 * that cannot be stat'ed proves nothing, the notification is posted. */
bool cn_transcript_moved(bool known_before, long long before, bool known_after, long long after);

enum cn_mode { CN_STOP, CN_ASK };
enum cn_outcome {
    CN_POSTED,        /* shown (replacing the session's last notification when there was one) */
    CN_FAILED,        /* no session bus or no server */
    CN_DROP_ANSWERED, /* ask: the transcript changed during the wait */
    CN_DROP_OVERTAKEN /* ask: a newer event of the session was recorded during the wait */
};

struct cn_backend {
    void *ctx;
    /* Show the notification, replacing replaces_id (0: none); its id in *id. */
    bool (*post)(void *ctx, uint32_t replaces_id, uint32_t *id);
    void (*sleep_ms)(void *ctx, long ms);
};

struct cn_opts {
    const char *runtime_dir; /* $XDG_RUNTIME_DIR, NULL when unset */
    const char *session_id;  /* NULL when the payload has none */
    const char *transcript;  /* transcript_path, NULL when the payload has none */
    long ask_delay_ms;
    time_t now;              /* for the sweep */
};

enum cn_outcome cn_run(enum cn_mode mode, const struct cn_opts *opts, const struct cn_backend *be);

#endif
