#include "bluez.h"

#include <string.h>

/* 1 connected, 0 disconnected, -1 when this change is not about "Connected". */
int nt_bluez_connected_change(sd_bus_message *m)
{
    const char *interface = NULL;
    int result = -1;
    if (sd_bus_message_read(m, "s", &interface) < 0 || strcmp(interface, NT_BLUEZ_DEVICE) != 0
        || sd_bus_message_enter_container(m, 'a', "{sv}") < 0) {
        return -1;
    }
    while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
        const char *key = NULL;
        if (sd_bus_message_read(m, "s", &key) < 0) {
            break;
        }
        if (strcmp(key, "Connected") == 0) {
            int value = 0;
            if (sd_bus_message_read(m, "v", "b", &value) >= 0) {
                result = value != 0 ? 1 : 0;
            }
        } else if (sd_bus_message_skip(m, "v") < 0) {
            break;
        }
        if (sd_bus_message_exit_container(m) < 0) {
            break;
        }
    }
    return result;
}
