/* text: the small pure pieces of the notification helpers. */
#ifndef NT_TEXT_H
#define NT_TEXT_H

#include <stdbool.h>
#include <stddef.h>

/* out = text with every run of whitespace as one space, trimmed, and cut to at most
 * max_chars characters (UTF-8 aware; the last one is then an ellipsis). */
void nt_short(const char *text, size_t max_chars, char *out, size_t outlen);

/* out = text with & < > as entities (Pango markup of a notification body). */
void nt_markup_escape(const char *text, char *out, size_t outlen);

/* Last component of a directory path ("/home/u/proj/" -> "proj"); "~" when there is none. */
void nt_project(const char *cwd, char *out, size_t outlen);

/* One /proc/PID/stat line: the process name and its parent's pid. false on garbage. */
bool nt_parse_stat(const char *stat, char *comm, size_t commlen, long *ppid);

/* The desktop entry of the window hosting a process of that name, NULL when it is none we
 * know ("codium" for VSCodium and friends, "kitty"). */
const char *nt_editor_of(const char *comm);

/* A BlueZ device path as an address, for a device without a name:
 * "/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF" -> "AA:BB:CC:DD:EE:FF". */
void nt_bt_address(const char *object_path, char *out, size_t outlen);

#endif
