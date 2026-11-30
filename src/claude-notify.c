/* claude-notify: desktop notifications for Claude Code hooks (CLI and the VSCodium
 * extension), wired in ~/.claude/settings.json.
 *
 *   claude-notify stop        Stop hook: "Claude finished" (click = focus window)
 *   claude-notify permission  Notification hook (permission_prompt): "Claude asks"
 *                             (click = focus window)
 *
 * Hook input arrives as JSON on stdin. Claude Code's own terminal notifications are off
 * (preferredNotifChannel = notifications_disabled in ~/.claude.json), otherwise kitty
 * shows each event a second time. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <jansson.h>

#include "notify.h"
#include "text.h"

#define INPUT_MAX (4U << 20)

/* Desktop entry of the window hosting this session, found by walking up the process
 * tree (no documented env var for it). */
static const char *editor(void)
{
    long pid = (long)getppid();
    for (int depth = 0; pid > 1 && depth < 64; depth++) {
        char path[64];
        char stat[512];
        (void)snprintf(path, sizeof path, "/proc/%ld/stat", pid);
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            break;
        }
        ssize_t n = read(fd, stat, sizeof stat - 1);
        (void)close(fd);
        char comm[64];
        long parent = 0;
        if (n <= 0) {
            break;
        }
        stat[n] = '\0';
        if (!nt_parse_stat(stat, comm, sizeof comm, &parent)) {
            break;
        }
        const char *entry = nt_editor_of(comm);
        if (entry != NULL) {
            return entry;
        }
        pid = parent;
    }
    return "kitty";
}

static json_t *read_input(void)
{
    char *text = malloc(INPUT_MAX + 1);
    if (text == NULL) {
        return NULL;
    }
    size_t used = fread(text, 1, INPUT_MAX, stdin);
    text[used] = '\0';
    json_t *data = json_loads(text, 0, NULL);
    free(text);
    return data;
}

static int show(const json_t *data, const char *what, const char *key, const char *fallback, size_t max_chars)
{
    char project[256];
    char cwd[4096];
    const char *dir = json_string_value(json_object_get(data, "cwd"));
    if ((dir == NULL || dir[0] == '\0') && getcwd(cwd, sizeof cwd) != NULL) {
        dir = cwd;
    }
    nt_project(dir, project, sizeof project);

    const char *message = json_string_value(json_object_get(data, key));
    if (message == NULL || message[0] == '\0') {
        message = fallback;
    }
    char summary[320];
    char brief[1024];   /* max_chars characters of up to 4 bytes */
    char body[4 * 1024]; /* each of them as an entity at worst */
    (void)snprintf(summary, sizeof summary, "%s \xC2\xB7 %s", what, project);
    nt_short(message, max_chars, brief, sizeof brief);
    /* Escape for markup only if the running server declares body-markup (swaync does; a
     * plain-text server would show the entities). */
    if (nt_server_can("body-markup")) {
        nt_markup_escape(brief, body, sizeof body);
    } else {
        (void)snprintf(body, sizeof body, "%s", brief);
    }
    static const char *const actions[] = {"default", "Open", NULL};
    const struct nt_note note = {
        .app = "Claude Code",
        .icon = "",
        .summary = summary,
        .body = body,
        .actions = actions,
        .desktop_entry = editor(),
        .category = NULL,
        .urgency = 1,
        .timeout_ms = -1,
    };
    return nt_notify(&note) ? 0 : 1;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";
    int status;
    json_t *data = read_input();
    if (strcmp(mode, "stop") == 0) {
        status = show(data, "Claude finished", "last_assistant_message", "Ready for what's next.", 160);
    } else if (strcmp(mode, "permission") == 0) {
        status = show(data, "Claude asks", "message", "Claude is waiting for your answer.", 220);
    } else {
        fprintf(stderr, "claude-notify: desktop notifications for Claude Code hooks: claude-notify stop|permission\n");
        status = 1;
    }
    json_decref(data);
    return status;
}
