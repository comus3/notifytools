#include "hold.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool nh_state_init(struct nh_state *st, const char *dir)
{
    return snprintf(st->dir, sizeof st->dir, "%s", dir) < (int)sizeof st->dir
        && snprintf(st->away, sizeof st->away, "%s/away", dir) < (int)sizeof st->away
        && snprintf(st->held, sizeof st->held, "%s/held.jsonl", dir) < (int)sizeof st->held
        && snprintf(st->skip, sizeof st->skip, "%s/skip", dir) < (int)sizeof st->skip;
}

static void make_dir(const struct nh_state *st)
{
    (void)mkdir(st->dir, 0700);
}

/* The whole file, written beside it first so a reader never sees half of it. */
static bool write_file(const struct nh_state *st, const char *path, const char *text)
{
    char tmp[NH_PATH_MAX + 8];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) {
        return false;
    }
    make_dir(st);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        return false;
    }
    size_t len = strlen(text);
    bool ok = write(fd, text, len) == (ssize_t)len;
    ok = close(fd) == 0 && ok;
    return ok && rename(tmp, path) == 0;
}

bool nh_read_away(const struct nh_state *st, bool *dnd_before)
{
    json_t *root = json_load_file(st->away, 0, NULL);
    bool away = root != NULL;
    if (away && dnd_before != NULL) {
        *dnd_before = json_is_true(json_object_get(root, "dnd_before"));
    }
    json_decref(root);
    return away;
}

bool nh_away(const struct nh_state *st)
{
    return nh_read_away(st, NULL);
}

static void write_away(const struct nh_state *st, bool dnd_before)
{
    (void)write_file(st, st->away, dnd_before ? "{\"dnd_before\": true}" : "{\"dnd_before\": false}");
}

void nh_write_skip(const struct nh_state *st, long n)
{
    if (n > 0) {
        char text[32];
        (void)snprintf(text, sizeof text, "%ld", n);
        (void)write_file(st, st->skip, text);
    }
}

bool nh_quiet(const struct nh_state *st, time_t now)
{
    struct stat sb;
    char text[32] = "";
    int fd = open(st->skip, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    ssize_t n = fstat(fd, &sb) == 0 ? read(fd, text, sizeof text - 1) : -1;
    (void)close(fd);
    if (n < 0) {
        return false;
    }
    text[n] = '\0';
    char *end = NULL;
    long left = strtol(text, &end, 10);
    while (end != NULL && isspace((unsigned char)*end)) {
        end++;
    }
    bool number = end != NULL && end != text && *end == '\0';
    if (!number && n > 0) {
        return false; /* not ours to judge */
    }
    if (now - sb.st_mtime > NH_SKIP_TTL || left <= 0) {
        (void)unlink(st->skip);
        return false;
    }
    if (left == 1) {
        (void)unlink(st->skip);
    } else {
        nh_write_skip(st, left - 1);
    }
    return true;
}

/* Text from other programs as a JSON string: bytes that are not UTF-8 become '?', the
 * notification is never refused for them. */
static json_t *text_field(const char *value)
{
    json_t *field = json_string(value);
    if (field != NULL) {
        return field;
    }
    char *copy = strdup(value);
    if (copy == NULL) {
        return NULL;
    }
    for (char *p = copy; *p != '\0'; p++) {
        if ((unsigned char)*p >= 0x80) {
            *p = '?';
        }
    }
    field = json_string(copy);
    free(copy);
    return field;
}

json_t *nh_item_from_env(const char *(*getenv_fn)(const char *name))
{
    static const struct {
        const char *var;
        const char *key;
        bool number;
    } fields[] = {
        {"SWAYNC_ID", "id", true}, {"SWAYNC_REPLACES_ID", "replaces", true}, {"SWAYNC_APP_NAME", "app", false},
        {"SWAYNC_DESKTOP_ENTRY", "desktop", false}, {"SWAYNC_SUMMARY", "summary", false},
        {"SWAYNC_BODY", "body", false}, {"SWAYNC_URGENCY", "urgency", false},
        {"SWAYNC_CATEGORY", "category", false}, {"SWAYNC_TIME", "time", false},
    };
    json_t *item = json_object();
    for (size_t i = 0; item != NULL && i < sizeof fields / sizeof fields[0]; i++) {
        const char *value = getenv_fn(fields[i].var);
        if (value == NULL || strcmp(value, "(null)") == 0) {
            value = "";
        }
        if (value[0] == '\0' && strcmp(fields[i].key, "urgency") == 0) {
            value = "Normal";
        }
        json_t *field = fields[i].number ? json_integer((json_int_t)strtoll(value, NULL, 10)) : text_field(value);
        if (field == NULL || json_object_set_new(item, fields[i].key, field) != 0) {
            json_decref(item);
            item = NULL;
        }
    }
    return item;
}

static long long id_of(const json_t *item, const char *key)
{
    return (long long)json_integer_value(json_object_get(item, key));
}

/* The held list in arrival order, the file removed. A replacement (replaces) takes the place
 * of the one it replaced; a later notification with an id already listed replaces it too. */
static json_t *take_held(const struct nh_state *st)
{
    json_t *items = json_array();
    FILE *f = fopen(st->held, "re");
    if (f != NULL && items != NULL) {
        char *line = NULL;
        size_t cap = 0;
        while (getline(&line, &cap, f) >= 0) {
            json_t *it = json_loads(line, 0, NULL);
            if (!json_is_object(it)) {
                json_decref(it);
                continue;
            }
            long long id = id_of(it, "id");
            long long replaces = id_of(it, "replaces");
            size_t index;
            json_t *other;
            bool placed = false;
            json_array_foreach(items, index, other) {
                long long oid = id_of(other, "id");
                if (oid != 0 && (oid == replaces || oid == id)) {
                    placed = json_array_set(items, index, it) == 0;
                    break;
                }
            }
            if (!placed) {
                (void)json_array_append(items, it);
            }
            json_decref(it);
        }
        free(line);
    }
    if (f != NULL) {
        (void)fclose(f);
    }
    (void)unlink(st->held);
    return items;
}

void nh_hold(const struct nh_state *st, const struct nh_backend *be)
{
    if (nh_away(st)) {
        return; /* a second inactive event must not record our own DND as the user's */
    }
    write_away(st, be->get_dnd(be->ctx)); /* before DND goes on: this is the user's choice */
    be->set_dnd(be->ctx, true);
}

static int by_name(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static bool is_critical(const json_t *item)
{
    const char *urgency = json_string_value(json_object_get(item, "urgency"));
    return urgency != NULL && strcmp(urgency, "Critical") == 0;
}

static void summarize(const struct nh_backend *be, const json_t *held)
{
    size_t total = json_array_size(held);
    const char **apps = calloc(total > 0 ? total : 1, sizeof *apps);
    if (apps == NULL) {
        return;
    }
    size_t count = 0;
    size_t index;
    json_t *item;
    json_array_foreach(held, index, item) {
        const char *app = json_string_value(json_object_get(item, "app"));
        if (app != NULL && app[0] != '\0') {
            apps[count++] = app;
        }
    }
    qsort(apps, count, sizeof *apps, by_name);
    size_t unique = 0;
    for (size_t i = 0; i < count; i++) {
        if (unique == 0 || strcmp(apps[unique - 1], apps[i]) != 0) {
            apps[unique++] = apps[i];
        }
    }
    be->summary_toast(be->ctx, total, apps, unique);
    free(apps);
}

void nh_release(const struct nh_state *st, const struct nh_backend *be)
{
    bool prior = false;
    if (!nh_read_away(st, &prior)) {
        return;
    }
    (void)unlink(st->away); /* first: what the toasts below trigger must not be noted */
    if (be->get_dnd(be->ctx) != prior) {
        be->set_dnd(be->ctx, prior);
    }
    json_t *held = take_held(st);
    size_t total = held != NULL ? json_array_size(held) : 0;
    if (prior || total == 0) {
        json_decref(held);
        return; /* the user's own DND: the center keeps them */
    }
    if (total <= NH_MAX_REPOP) {
        /* a critical one is never closed and re-sent: swaync shows it even in DND, and a
         * re-send would lose its actions and cut its sender's `notify-send --wait` link (an
         * alert waiting for its answer); it stays exactly as swaync has it */
        long resend = 0;
        size_t index;
        json_t *item;
        json_array_foreach(held, index, item) {
            resend += is_critical(item) ? 0 : 1;
        }
        nh_write_skip(st, resend - 1);
        json_array_foreach(held, index, item) {
            if (!is_critical(item)) {
                be->close(be->ctx, id_of(item, "id"));
                be->toast(be->ctx, item);
            }
        }
    } else {
        summarize(be, held);
    }
    json_decref(held);
}

bool nh_record(const struct nh_state *st, const json_t *item)
{
    if (!nh_away(st)) {
        return false;
    }
    char *line = json_dumps(item, JSON_COMPACT);
    if (line == NULL) {
        return false;
    }
    make_dir(st);
    bool ok = false;
    int fd = open(st->held, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd >= 0) {
        /* one write per line: two hooks at once never interleave */
        size_t len = strlen(line);
        char *whole = malloc(len + 2);
        if (whole != NULL) {
            memcpy(whole, line, len);
            whole[len] = '\n';
            ok = write(fd, whole, len + 1) == (ssize_t)(len + 1);
            free(whole);
        }
        (void)close(fd);
    }
    free(line);
    return ok;
}

int nh_read_active_file(const char *path)
{
    char text[16] = "";
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    ssize_t n = read(fd, text, sizeof text - 1);
    (void)close(fd);
    if (n <= 0) {
        return -1;
    }
    text[n] = '\0';
    char *start = text;
    while (isspace((unsigned char)*start)) {
        start++;
    }
    size_t len = strlen(start);
    while (len > 0 && isspace((unsigned char)start[len - 1])) {
        start[--len] = '\0';
    }
    for (size_t i = 0; i < len; i++) {
        start[i] = (char)tolower((unsigned char)start[i]);
    }
    return strcmp(start, "yes") == 0 ? 1 : strcmp(start, "no") == 0 ? 0 : -1;
}
