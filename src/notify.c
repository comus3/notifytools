#include "notify.h"

#include <string.h>

#include <systemd/sd-bus.h>

#define NAME "org.freedesktop.Notifications"
#define PATH "/org/freedesktop/Notifications"
#define CALL_TIMEOUT_USEC (5 * 1000 * 1000ULL)

bool nt_server_can(const char *capability)
{
    sd_bus *bus = NULL;
    sd_bus_message *call = NULL;
    sd_bus_message *reply = NULL;
    bool can = false;
    if (sd_bus_open_user(&bus) >= 0
        && sd_bus_message_new_method_call(bus, &call, NAME, PATH, NAME, "GetCapabilities") >= 0
        && sd_bus_call(bus, call, 2 * 1000 * 1000ULL, NULL, &reply) >= 0
        && sd_bus_message_enter_container(reply, 'a', "s") >= 0) {
        const char *item = NULL;
        while (sd_bus_message_read(reply, "s", &item) > 0) {
            can = can || strcmp(item, capability) == 0;
        }
    }
    sd_bus_message_unref(reply);
    sd_bus_message_unref(call);
    sd_bus_flush_close_unref(bus);
    return can;
}

bool nt_notify_on(sd_bus *bus, const struct nt_note *note, uint32_t *id)
{
    sd_bus_message *call = NULL;
    sd_bus_message *reply = NULL;
    bool ok = sd_bus_message_new_method_call(bus, &call, NAME, PATH, NAME, "Notify") >= 0
        && sd_bus_message_append(call, "susss", note->app, note->replaces_id, note->icon, note->summary, note->body) >= 0
        && sd_bus_message_open_container(call, 'a', "s") >= 0;
    for (const char *const *a = note->actions; ok && a != NULL && *a != NULL; a++) {
        ok = sd_bus_message_append(call, "s", *a) >= 0;
    }
    ok = ok && sd_bus_message_close_container(call) >= 0
        && sd_bus_message_open_container(call, 'a', "{sv}") >= 0
        && sd_bus_message_append(call, "{sv}", "urgency", "y", note->urgency) >= 0;
    if (ok && note->desktop_entry != NULL) {
        ok = sd_bus_message_append(call, "{sv}", "desktop-entry", "s", note->desktop_entry) >= 0;
    }
    if (ok && note->category != NULL) {
        ok = sd_bus_message_append(call, "{sv}", "category", "s", note->category) >= 0;
    }
    uint32_t got = 0;
    ok = ok && sd_bus_message_close_container(call) >= 0
        && sd_bus_message_append(call, "i", note->timeout_ms) >= 0
        && sd_bus_call(bus, call, CALL_TIMEOUT_USEC, NULL, &reply) >= 0
        && sd_bus_message_read(reply, "u", &got) >= 0;
    if (ok && id != NULL) {
        *id = got;
    }
    sd_bus_message_unref(reply);
    sd_bus_message_unref(call);
    return ok;
}

bool nt_notify(const struct nt_note *note)
{
    sd_bus *bus = NULL;
    bool ok = sd_bus_open_user(&bus) >= 0 && nt_notify_on(bus, note, NULL);
    sd_bus_flush_close_unref(bus);
    return ok;
}
