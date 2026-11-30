/* bluez: reading BlueZ's PropertiesChanged signals. */
#ifndef NT_BLUEZ_H
#define NT_BLUEZ_H

#include <systemd/sd-bus.h>

#define NT_BLUEZ_DEVICE "org.bluez.Device1"

/* A PropertiesChanged signal ("sa{sv}as"): 1 when a device got connected, 0 disconnected,
 * -1 when it is not about a device's "Connected". */
int nt_bluez_connected_change(sd_bus_message *m);

#endif
