/* bluez.c on real D-Bus messages, built here the way BlueZ sends them (needs a user bus
 * to build messages on: without one, as in a bare chroot, the test is skipped). */
#include <stdbool.h>

#include "bluez.h"
#include "check.h"

/* PropertiesChanged(interface, {first: variant, "Connected": connected, ...}, []). */
static sd_bus_message *change(sd_bus *bus, const char *interface, bool with_connected, int connected)
{
    sd_bus_message *m = NULL;
    bool ok = sd_bus_message_new_signal(bus, &m, "/org/bluez/hci0/dev_AA_BB", "org.freedesktop.DBus.Properties",
                                        "PropertiesChanged") >= 0
        && sd_bus_message_append(m, "s", interface) >= 0
        && sd_bus_message_open_container(m, 'a', "{sv}") >= 0
        && sd_bus_message_append(m, "{sv}", "RSSI", "n", (int16_t)-60) >= 0
        && sd_bus_message_append(m, "{sv}", "Name", "s", "Headphones") >= 0;
    if (ok && with_connected) {
        ok = sd_bus_message_append(m, "{sv}", "Connected", "b", connected) >= 0
            && sd_bus_message_append(m, "{sv}", "ServicesResolved", "b", 1) >= 0;
    }
    ok = ok && sd_bus_message_close_container(m) >= 0 && sd_bus_message_append(m, "as", 0) >= 0
        && sd_bus_message_seal(m, 1, 0) >= 0 && sd_bus_message_rewind(m, 1) >= 0;
    CHECK(ok);
    return m;
}

int main(void)
{
    sd_bus *bus = NULL;
    if (sd_bus_open_user(&bus) < 0) {
        printf("test_bluez: SKIPPED (no user bus)\n");
        return 0;
    }
    sd_bus_message *m = change(bus, NT_BLUEZ_DEVICE, true, 1);
    CHECK(nt_bluez_connected_change(m) == 1);
    sd_bus_message_unref(m);

    m = change(bus, NT_BLUEZ_DEVICE, true, 0);
    CHECK(nt_bluez_connected_change(m) == 0);
    sd_bus_message_unref(m);

    m = change(bus, NT_BLUEZ_DEVICE, false, 0); /* signal strength only */
    CHECK(nt_bluez_connected_change(m) == -1);
    sd_bus_message_unref(m);

    m = change(bus, "org.bluez.MediaTransport1", true, 1); /* another interface's Connected */
    CHECK(nt_bluez_connected_change(m) == -1);
    sd_bus_message_unref(m);

    sd_bus_flush_close_unref(bus);
    return check_result("test_bluez");
}
