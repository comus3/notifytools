#include "session.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define DIR_NAME "claude-notify"
#define SUFFIX ".state"

static bool sid_char(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_'
        || c == '-';
}

/* The first len bytes of text form a usable session id. */
static bool sid_ok_n(const char *text, size_t len)
{
    if (len == 0 || len > CN_SID_MAX || text[0] == '.') {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        if (!sid_char(text[i])) {
            return false;
        }
    }
    return true;
}

bool cn_sid_ok(const char *sid)
{
    return sid != NULL && sid_ok_n(sid, strnlen(sid, CN_SID_MAX + 1));
}

/* A decimal number without sign or spaces, at text; *end after it. */
static bool parse_u64(const char *text, const char **end, uint64_t *out)
{
    if (*text < '0' || *text > '9') {
        return false;
    }
    errno = 0;
    char *stop = NULL;
    unsigned long long v = strtoull(text, &stop, 10);
    if (errno != 0) {
        return false;
    }
    *out = (uint64_t)v;
    *end = stop;
    return true;
}

bool cn_state_parse(const char *text, struct cn_state *st)
{
    uint64_t seq = 0;
    uint64_t id = 0;
    const char *p = text;
    bool ok = text != NULL && parse_u64(p, &p, &seq) && *p++ == ' ' && parse_u64(p, &p, &id) && id <= UINT32_MAX
        && (*p == '\0' || (p[0] == '\n' && p[1] == '\0'));
    st->seq = ok ? seq : 0;
    st->id = ok ? (uint32_t)id : 0;
    return ok;
}

static bool ends_with(const char *text, size_t len, const char *suffix, size_t *stem)
{
    size_t n = strlen(suffix);
    if (len < n || memcmp(text + len - n, suffix, n) != 0) {
        return false;
    }
    *stem = len - n;
    return true;
}

bool cn_owned_name(const char *name)
{
    size_t len = strnlen(name, CN_SID_MAX + 64);
    size_t stem = 0;
    if (ends_with(name, len, ".tmp", &stem)) {
        /* "<sid>.state.<digits>.tmp" */
        size_t digits = 0;
        while (stem > 0 && name[stem - 1] >= '0' && name[stem - 1] <= '9') {
            stem--;
            digits++;
        }
        if (digits == 0 || stem == 0 || name[stem - 1] != '.') {
            return false;
        }
        len = stem - 1;
    }
    return ends_with(name, len, SUFFIX, &stem) && sid_ok_n(name, stem);
}

long cn_delay_ms(const char *text)
{
    if (text == NULL || *text < '0' || *text > '9') {
        return CN_ASK_DELAY_MS;
    }
    errno = 0;
    char *end = NULL;
    long v = strtol(text, &end, 10);
    if (errno != 0 || *end != '\0' || v > CN_ASK_DELAY_MAX_MS) {
        return CN_ASK_DELAY_MS;
    }
    return v;
}

bool cn_store_open(struct cn_store *store, const char *runtime_dir, const char *sid)
{
    store->dirfd = -1;
    store->name[0] = '\0';
    char path[4096];
    if (runtime_dir == NULL || runtime_dir[0] != '/' || !cn_sid_ok(sid)
        || snprintf(path, sizeof path, "%s/" DIR_NAME, runtime_dir) >= (int)sizeof path
        || snprintf(store->name, sizeof store->name, "%s" SUFFIX, sid) >= (int)sizeof store->name) {
        return false;
    }
    if (mkdir(path, 0700) != 0 && errno != EEXIST) {
        return false;
    }
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    struct stat sb;
    if (fd < 0) {
        return false;
    }
    /* Ours and private, or no state at all (someone else's directory is never written into). */
    if (fstat(fd, &sb) != 0 || !S_ISDIR(sb.st_mode) || sb.st_uid != geteuid() || (sb.st_mode & 077) != 0) {
        (void)close(fd);
        return false;
    }
    store->dirfd = fd;
    return true;
}

void cn_store_close(struct cn_store *store)
{
    if (store->dirfd >= 0) {
        (void)close(store->dirfd);
    }
    store->dirfd = -1;
}

bool cn_lock(const struct cn_store *store)
{
    int r;
    do {
        r = flock(store->dirfd, LOCK_EX);
    } while (r != 0 && errno == EINTR);
    return r == 0;
}

void cn_unlock(const struct cn_store *store)
{
    (void)flock(store->dirfd, LOCK_UN);
}

void cn_state_read(const struct cn_store *store, struct cn_state *st)
{
    char text[64];
    ssize_t n = -1;
    int fd = openat(store->dirfd, store->name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd >= 0) {
        n = read(fd, text, sizeof text - 1);
        (void)close(fd);
    }
    text[n > 0 ? n : 0] = '\0';
    (void)cn_state_parse(text, st);
}

bool cn_state_write(const struct cn_store *store, const struct cn_state *st)
{
    char tmp[sizeof store->name + 32];
    char text[64];
    int len = snprintf(text, sizeof text, "%" PRIu64 " %" PRIu32 "\n", st->seq, st->id);
    if (snprintf(tmp, sizeof tmp, "%s.%ld.tmp", store->name, (long)getpid()) >= (int)sizeof tmp || len <= 0
        || len >= (int)sizeof text) {
        return false;
    }
    (void)unlinkat(store->dirfd, tmp, 0); /* a leftover of a crashed run with our pid */
    int fd = openat(store->dirfd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        return false;
    }
    bool ok = write(fd, text, (size_t)len) == (ssize_t)len;
    ok = close(fd) == 0 && ok;
    ok = ok && renameat(store->dirfd, tmp, store->dirfd, store->name) == 0;
    if (!ok) {
        (void)unlinkat(store->dirfd, tmp, 0);
    }
    return ok;
}

int cn_sweep(const struct cn_store *store, time_t now, long max_age)
{
    int fd = dup(store->dirfd);
    if (fd < 0) {
        return 0;
    }
    DIR *dir = fdopendir(fd);
    if (dir == NULL) {
        (void)close(fd);
        return 0;
    }
    /* fdopendir shares the offset with the store's descriptor: start from the top. */
    rewinddir(dir);
    int removed = 0;
    const struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        struct stat sb;
        if (cn_owned_name(entry->d_name)
            && fstatat(store->dirfd, entry->d_name, &sb, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(sb.st_mode)
            && (long long)now - (long long)sb.st_mtime > (long long)max_age
            && unlinkat(store->dirfd, entry->d_name, 0) == 0) {
            removed++;
        }
    }
    (void)closedir(dir);
    return removed;
}

bool cn_transcript_moved(bool known_before, long long before, bool known_after, long long after)
{
    return known_before && known_after && before != after;
}

static bool file_size(const char *path, long long *size)
{
    struct stat sb;
    if (path == NULL || path[0] == '\0' || stat(path, &sb) != 0) {
        return false;
    }
    *size = (long long)sb.st_size;
    return true;
}

/* Under the lock: post, replacing the session's last notification, and remember the new one.
 * mine: the event this run recorded; 0 to skip the overtaken check. */
static enum cn_outcome post_locked(const struct cn_store *store, uint64_t mine, const struct cn_backend *be)
{
    struct cn_state st;
    cn_state_read(store, &st);
    if (mine != 0 && st.seq != mine) {
        return CN_DROP_OVERTAKEN;
    }
    uint32_t id = 0;
    if (!be->post(be->ctx, st.id, &id)) {
        return CN_FAILED;
    }
    st.id = id;
    (void)cn_state_write(store, &st);
    return CN_POSTED;
}

enum cn_outcome cn_run(enum cn_mode mode, const struct cn_opts *opts, const struct cn_backend *be)
{
    struct cn_store store;
    if (!cn_store_open(&store, opts->runtime_dir, opts->session_id) || !cn_lock(&store)) {
        /* No state: as 0.1.0, at once, a new notification each time. */
        cn_store_close(&store);
        uint32_t id = 0;
        return be->post(be->ctx, 0, &id) ? CN_POSTED : CN_FAILED;
    }
    (void)cn_sweep(&store, opts->now, CN_STATE_MAX_AGE);

    /* Record the event at once: an older "asks" still waiting sees it was overtaken. */
    struct cn_state st;
    cn_state_read(&store, &st);
    st.seq++;
    uint64_t mine = st.seq;
    bool recorded = cn_state_write(&store, &st);

    enum cn_outcome out;
    if (mode == CN_STOP || opts->ask_delay_ms <= 0 || !recorded) {
        out = post_locked(&store, 0, be);
        cn_unlock(&store);
        cn_store_close(&store);
        return out;
    }
    cn_unlock(&store);

    /* "Claude asks": wait, then post only if the prompt is still open. The hooks are
     * configured "async": true, so this sleep does not hold Claude Code up.
     * The baseline size is taken a moment in (CN_SETTLE_MAX_MS, or a quarter of a shorter
     * delay): Claude Code writes its transcript through a short write queue, so the line that
     * asked may land just after the hook started. */
    long settle = opts->ask_delay_ms / 4 < CN_SETTLE_MAX_MS ? opts->ask_delay_ms / 4 : CN_SETTLE_MAX_MS;
    long long before = 0;
    long long after = 0;
    if (settle > 0) {
        be->sleep_ms(be->ctx, settle);
    }
    bool known_before = file_size(opts->transcript, &before);
    be->sleep_ms(be->ctx, opts->ask_delay_ms - settle);
    bool known_after = file_size(opts->transcript, &after);
    if (cn_transcript_moved(known_before, before, known_after, after)) {
        cn_store_close(&store);
        return CN_DROP_ANSWERED;
    }
    if (!cn_lock(&store)) {
        cn_store_close(&store);
        return CN_FAILED;
    }
    out = post_locked(&store, mine, be);
    cn_unlock(&store);
    cn_store_close(&store);
    return out;
}
