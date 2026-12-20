/* notify: org.freedesktop.Notifications over sd-bus (no notify-send process, no GLib). */
#ifndef NT_NOTIFY_H
#define NT_NOTIFY_H

#include <stdbool.h>
#include <stdint.h>

struct nt_note {
    const char *app;            /* app name */
    const char *icon;           /* icon name, "" for none */
    const char *summary;
    const char *body;
    const char *const *actions; /* key, label, key, label..., NULL terminated; NULL for none */
    const char *desktop_entry;  /* hint, NULL to leave out */
    const char *category;       /* hint, NULL to leave out */
    uint8_t urgency;            /* 0 low, 1 normal, 2 critical */
    int32_t timeout_ms;         /* -1: the server's default */
    uint32_t replaces_id;       /* a notification of ours to replace in place, 0 for a new one */
};

/* Does the running notification server declare this capability ("body-markup")? */
bool nt_server_can(const char *capability);

/* Show it. false when there is no session bus or no server. */
bool nt_notify(const struct nt_note *note);

struct sd_bus;
/* The same on a bus the caller holds; the notification's id in *id (when not NULL). */
bool nt_notify_on(struct sd_bus *bus, const struct nt_note *note, uint32_t *id);

#endif
