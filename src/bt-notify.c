/* bt-notify: a notification when a Bluetooth device connects or disconnects.
 * Listens to BlueZ on the system bus (org.bluez.Device1 "Connected" changes), started by
 * the session's autostart; one thread, asleep between events. */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include <systemd/sd-bus.h>

#include "bluez.h"
#include "notify.h"
#include "text.h"

#define DEVICE NT_BLUEZ_DEVICE

/* The device's name, or its address when BlueZ has none (or does not answer). */
static void device_name(sd_bus *bus, const char *path, char *out, size_t outlen)
{
    sd_bus_error error = SD_BUS_ERROR_NULL;
    char *name = NULL;
    if (sd_bus_get_property_string(bus, "org.bluez", path, DEVICE, "Name", &error, &name) >= 0 && name != NULL
        && name[0] != '\0') {
        (void)snprintf(out, outlen, "%s", name);
    } else {
        nt_bt_address(path, out, outlen);
    }
    free(name);
    sd_bus_error_free(&error);
}

static int on_properties_changed(sd_bus_message *m, void *userdata, sd_bus_error *ret_error)
{
    (void)userdata;
    (void)ret_error;
    int connected = nt_bluez_connected_change(m);
    const char *path = sd_bus_message_get_path(m);
    if (connected < 0 || path == NULL) {
        return 0;
    }
    char name[256];
    char body[320];
    device_name(sd_bus_message_get_bus(m), path, name, sizeof name);
    (void)snprintf(body, sizeof body, "%s: %s", connected ? "Connected" : "Disconnected", name);
    const struct nt_note note = {
        .app = "notify-send", /* what this was sent with before: rules may know the name */
        .icon = connected ? "bluetooth-active-symbolic" : "bluetooth-disconnected-symbolic",
        .summary = "Bluetooth",
        .body = body,
        .actions = NULL,
        .desktop_entry = NULL,
        .category = NULL,
        .urgency = connected ? 1 : 0,
        .timeout_ms = -1,
    };
    (void)nt_notify(&note);
    return 0;
}

int main(void)
{
    sd_bus *bus = NULL;
    int r = sd_bus_open_system(&bus);
    if (r >= 0) {
        r = sd_bus_match_signal(bus, NULL, "org.bluez", NULL, "org.freedesktop.DBus.Properties",
                                "PropertiesChanged", on_properties_changed, NULL);
    }
    while (r >= 0) {
        r = sd_bus_process(bus, NULL);
        if (r == 0) {
            r = sd_bus_wait(bus, UINT64_MAX);
        }
    }
    fprintf(stderr, "bt-notify: system bus: %s\n", strerror(-r));
    sd_bus_flush_close_unref(bus);
    return 1;
}
