/* text.c: shortening, escaping, process and device names. */
#include <string.h>

#include "check.h"
#include "text.h"

static void test_short(void)
{
    char out[64];
    nt_short("  hello \n\t world  ", 160, out, sizeof out);
    CHECK(strcmp(out, "hello world") == 0);
    nt_short("abcdef", 6, out, sizeof out);
    CHECK(strcmp(out, "abcdef") == 0); /* exactly fits: untouched */
    nt_short("abcdefg", 6, out, sizeof out);
    CHECK(strcmp(out, "abcde\xE2\x80\xA6") == 0); /* 5 kept + the ellipsis = 6 characters */
    nt_short("ab cd ef", 5, out, sizeof out);
    CHECK(strcmp(out, "ab c\xE2\x80\xA6") == 0);
    nt_short("ab   ", 2, out, sizeof out);
    CHECK(strcmp(out, "ab") == 0); /* trailing space is not a character too many */
    nt_short("x", 1, out, sizeof out);
    CHECK(strcmp(out, "x") == 0);
    nt_short("xy", 1, out, sizeof out);
    CHECK(strcmp(out, "\xE2\x80\xA6") == 0);
    nt_short("", 10, out, sizeof out);
    CHECK(out[0] == '\0');
    nt_short(NULL, 10, out, sizeof out);
    CHECK(out[0] == '\0');
    nt_short("abc", 0, out, sizeof out);
    CHECK(out[0] == '\0');

    /* characters, not bytes: "été là" is 6 characters, 8 bytes */
    nt_short("\xC3\xA9t\xC3\xA9 l\xC3\xA0", 6, out, sizeof out);
    CHECK(strcmp(out, "\xC3\xA9t\xC3\xA9 l\xC3\xA0") == 0);
    nt_short("\xC3\xA9t\xC3\xA9 l\xC3\xA0!", 6, out, sizeof out);
    CHECK(strcmp(out, "\xC3\xA9t\xC3\xA9 l\xE2\x80\xA6") == 0);

    /* a buffer too small: cut on a character, ellipsis kept, never overrun */
    char tiny[8];
    memset(tiny, 'Z', sizeof tiny);
    nt_short("\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9", 160, tiny, sizeof tiny);
    CHECK(strcmp(tiny, "\xC3\xA9\xC3\xA9\xE2\x80\xA6") == 0);
    char one[1] = {'Z'};
    nt_short("abc", 10, one, sizeof one);
    CHECK(one[0] == '\0');
    /* broken UTF-8 is carried byte by byte, not read past */
    nt_short("a\xC3", 10, out, sizeof out);
    CHECK(strcmp(out, "a\xC3") == 0);
}

static void test_escape(void)
{
    char out[64];
    nt_markup_escape("a < b && c > d \"q\"", out, sizeof out);
    CHECK(strcmp(out, "a &lt; b &amp;&amp; c &gt; d \"q\"") == 0);
    nt_markup_escape("", out, sizeof out);
    CHECK(out[0] == '\0');
    /* no half entity, no half character at the end of a full buffer */
    char tiny[6];
    nt_markup_escape("ab&cd", tiny, sizeof tiny);
    CHECK(strcmp(tiny, "ab") == 0);
    nt_markup_escape("abcd\xC3\xA9", tiny, sizeof tiny);
    CHECK(strcmp(tiny, "abcd") == 0);
}

static void test_project(void)
{
    char out[32];
    nt_project("/home/u/project", out, sizeof out);
    CHECK(strcmp(out, "project") == 0);
    nt_project("/home/u/project///", out, sizeof out);
    CHECK(strcmp(out, "project") == 0);
    nt_project("plain", out, sizeof out);
    CHECK(strcmp(out, "plain") == 0);
    nt_project("/", out, sizeof out);
    CHECK(strcmp(out, "~") == 0);
    nt_project("", out, sizeof out);
    CHECK(strcmp(out, "~") == 0);
    nt_project(NULL, out, sizeof out);
    CHECK(strcmp(out, "~") == 0);
    char tiny[4];
    nt_project("/x/abcdefgh", tiny, sizeof tiny);
    CHECK(strcmp(tiny, "abc") == 0);
}

static void test_stat(void)
{
    char comm[32];
    long ppid = 0;
    CHECK(nt_parse_stat("4242 (kitty) S 1700 4242 4242 0 -1 4194304", comm, sizeof comm, &ppid));
    CHECK(strcmp(comm, "kitty") == 0 && ppid == 1700);
    /* a name with spaces and parentheses */
    CHECK(nt_parse_stat("7 (Web Content (x)) R 6 7", comm, sizeof comm, &ppid));
    CHECK(strcmp(comm, "Web Content (x)") == 0 && ppid == 6);
    CHECK(!nt_parse_stat("garbage", comm, sizeof comm, &ppid));
    CHECK(!nt_parse_stat("7 (x)", comm, sizeof comm, &ppid));
    CHECK(!nt_parse_stat("7 (x) S", comm, sizeof comm, &ppid));
    CHECK(!nt_parse_stat("7 (x) S abc", comm, sizeof comm, &ppid));
    char tiny[4];
    CHECK(nt_parse_stat("7 (longname) S 3 ", tiny, sizeof tiny, &ppid));
    CHECK(strcmp(tiny, "lon") == 0 && ppid == 3);

    CHECK(strcmp(nt_editor_of("codium"), "codium") == 0);
    CHECK(strcmp(nt_editor_of("code-oss"), "codium") == 0);
    CHECK(strcmp(nt_editor_of("code"), "codium") == 0);
    CHECK(strcmp(nt_editor_of("kitty"), "kitty") == 0);
    CHECK(nt_editor_of("bash") == NULL);
    CHECK(nt_editor_of("") == NULL);
}

static void test_bt_address(void)
{
    char out[32];
    nt_bt_address("/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF", out, sizeof out);
    CHECK(strcmp(out, "AA:BB:CC:DD:EE:FF") == 0);
    nt_bt_address("/org/bluez/hci0", out, sizeof out);
    CHECK(strcmp(out, "hci0") == 0);
    nt_bt_address("dev_1_2", out, sizeof out);
    CHECK(strcmp(out, "1:2") == 0);
    char tiny[6];
    nt_bt_address("/org/bluez/hci0/dev_AA_BB_CC", tiny, sizeof tiny);
    CHECK(strcmp(tiny, "AA:BB") == 0);
}

int main(void)
{
    test_short();
    test_escape();
    test_project();
    test_stat();
    test_bt_address();
    return check_result("test_text");
}
