#include "text.h"

#include <stdlib.h>
#include <string.h>

static bool is_space(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

/* Bytes of the UTF-8 character starting at p (1 for anything malformed). */
static size_t char_len(const char *p)
{
    unsigned char c = (unsigned char)p[0];
    size_t want = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
    for (size_t i = 1; i < want; i++) {
        if (((unsigned char)p[i] & 0xC0) != 0x80) {
            return 1;
        }
    }
    return want;
}

void nt_short(const char *text, size_t max_chars, char *out, size_t outlen)
{
    static const char ellipsis[] = "\xE2\x80\xA6";
    const size_t ell = sizeof ellipsis - 1;
    if (outlen == 0) {
        return;
    }
    out[0] = '\0';
    if (text == NULL || max_chars == 0) {
        return;
    }
    size_t used = 0;       /* bytes written */
    size_t chars = 0;      /* characters written */
    size_t cut_at = 0;     /* bytes after max_chars - 1 characters: where the ellipsis goes */
    bool pending_space = false;
    const char *p = text;
    while (*p != '\0') {
        if (is_space((unsigned char)*p)) {
            pending_space = chars > 0;
            p++;
            continue;
        }
        size_t len = char_len(p);
        size_t pieces = pending_space ? 2 : 1;
        for (size_t piece = 0; piece < pieces; piece++) {
            bool space = pending_space && piece == 0;
            size_t n = space ? 1 : len;
            if (chars == max_chars || used + n + ell + 1 > outlen) {
                /* one character too many: the last one kept becomes the ellipsis */
                size_t at = chars == max_chars ? cut_at : used;
                if (at + ell + 1 <= outlen) {
                    memcpy(out + at, ellipsis, ell + 1);
                } else {
                    out[at < outlen ? at : outlen - 1] = '\0';
                }
                return;
            }
            if (chars == max_chars - 1) {
                cut_at = used;
            }
            if (space) {
                out[used] = ' ';
            } else {
                memcpy(out + used, p, n);
            }
            used += n;
            chars++;
            out[used] = '\0';
        }
        pending_space = false;
        p += len;
    }
}

void nt_markup_escape(const char *text, char *out, size_t outlen)
{
    size_t used = 0;
    if (outlen == 0) {
        return;
    }
    const char *p = text;
    while (p != NULL && *p != '\0') {
        const char *entity = *p == '&' ? "&amp;" : *p == '<' ? "&lt;" : *p == '>' ? "&gt;" : NULL;
        size_t take = entity != NULL ? 1 : char_len(p);
        size_t n = entity != NULL ? strlen(entity) : take;
        if (used + n + 1 > outlen) {
            break; /* whole characters and whole entities only */
        }
        memcpy(out + used, entity != NULL ? entity : p, n);
        used += n;
        p += take;
    }
    out[used] = '\0';
}

void nt_project(const char *cwd, char *out, size_t outlen)
{
    if (outlen == 0) {
        return;
    }
    const char *end = cwd != NULL ? cwd + strlen(cwd) : NULL;
    while (end != NULL && end > cwd && end[-1] == '/') {
        end--;
    }
    const char *start = end;
    while (start != NULL && start > cwd && start[-1] != '/') {
        start--;
    }
    size_t len = (start != NULL) ? (size_t)(end - start) : 0;
    if (len == 0) {
        start = "~";
        len = 1;
    }
    if (len >= outlen) {
        len = outlen - 1;
    }
    memcpy(out, start, len);
    out[len] = '\0';
}

bool nt_parse_stat(const char *stat, char *comm, size_t commlen, long *ppid)
{
    const char *open = strchr(stat, '(');
    const char *close = strrchr(stat, ')'); /* the name may hold parentheses itself */
    if (open == NULL || close == NULL || close < open || commlen == 0) {
        return false;
    }
    size_t len = (size_t)(close - open - 1);
    if (len >= commlen) {
        len = commlen - 1;
    }
    memcpy(comm, open + 1, len);
    comm[len] = '\0';
    /* ") S PPID ..." */
    if (close[1] != ' ' || close[2] == '\0' || close[3] != ' ') {
        return false;
    }
    char *end = NULL;
    long value = strtol(close + 4, &end, 10);
    if (end == close + 4) {
        return false;
    }
    *ppid = value;
    return true;
}

const char *nt_editor_of(const char *comm)
{
    if (strcmp(comm, "codium") == 0 || strcmp(comm, "code-oss") == 0 || strcmp(comm, "code") == 0) {
        return "codium";
    }
    if (strcmp(comm, "kitty") == 0) {
        return "kitty";
    }
    return NULL;
}

void nt_bt_address(const char *object_path, char *out, size_t outlen)
{
    if (outlen == 0) {
        return;
    }
    const char *last = strrchr(object_path, '/');
    last = last != NULL ? last + 1 : object_path;
    if (strncmp(last, "dev_", 4) == 0) {
        last += 4;
    }
    size_t len = strlen(last);
    if (len >= outlen) {
        len = outlen - 1;
    }
    for (size_t i = 0; i < len; i++) {
        out[i] = last[i] == '_' ? ':' : last[i];
    }
    out[len] = '\0';
}
