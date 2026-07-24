/*
 * SPDX-License-Identifier: 0BSD
 *
 * Unit and live-sysfs test suite for plugd (ADR 0025 patches 1-5 and D15).
 */

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <libudev.h>

static int tests_run = 0;
static int tests_failed = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __func__, __LINE__, #cond); \
        return 1; \
    } \
} while (0)

#define CHECK_STREQ(actual, expected) do { \
    const char *_a = (actual); \
    const char *_e = (expected); \
    if (!_a || strcmp(_a, _e) != 0) { \
        fprintf(stderr, "FAIL %s:%d: %s = \"%s\", expected \"%s\"\n", \
                __func__, __LINE__, #actual, _a ? _a : "(null)", _e); \
        return 1; \
    } \
} while (0)

static void run_test(const char *name, int (*fn)(void))
{
    int rc;

    tests_run++;
    rc = fn();
    if (rc == 0) {
        printf("PASS %s\n", name);
    }
    else {
        printf("FAIL %s\n", name);
        tests_failed++;
    }
}

static int mkdir_p(const char *path)
{
    char buf[PATH_MAX];
    size_t len = strlen(path);
    char *p;

    if (len == 0 || len >= sizeof(buf)) {
        return -1;
    }

    memcpy(buf, path, len + 1);

    for (p = buf + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(buf, 0755) != 0 && errno != EEXIST) {
                return -1;
            }
            *p = '/';
        }
    }

    if (mkdir(buf, 0755) != 0 && errno != EEXIST) {
        return -1;
    }

    return 0;
}

static int write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    size_t len;

    if (!f) {
        return -1;
    }

    len = strlen(text);
    if (len > 0 && fwrite(text, 1, len, f) != len) {
        fclose(f);
        return -1;
    }

    return fclose(f);
}

static void rm_rf(const char *path)
{
    struct stat st;
    struct dirent *de;
    DIR *d;

    if (lstat(path, &st) != 0) {
        return;
    }

    if (!S_ISDIR(st.st_mode)) {
        unlink(path);
        return;
    }

    d = opendir(path);
    if (d) {
        while ((de = readdir(d)) != NULL) {
            char child[PATH_MAX];
            int n;

            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
                continue;
            }

            n = snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
            if (n > 0 && (size_t)n < sizeof(child)) {
                rm_rf(child);
            }
        }
        closedir(d);
    }

    rmdir(path);
}

static int make_path(char *out, size_t outlen, const char *base, const char *rel)
{
    int n = snprintf(out, outlen, "%s/%s", base, rel);
    return (n > 0 && (size_t)n < outlen) ? 0 : -1;
}

static int test_core_lifecycle(void)
{
    struct udev *u = udev_new();
    struct udev_monitor *m;

    CHECK(u != NULL);
    CHECK(udev_ref(u) == u);
    CHECK(udev_unref(u) == u);

    CHECK(udev_monitor_new_from_netlink(u, "invalid") == NULL);

    m = udev_monitor_new_from_netlink(u, "udev");
    CHECK(m != NULL);
    CHECK(udev_monitor_get_udev(m) == u);
    CHECK(udev_monitor_get_fd(m) >= 0);
    CHECK(udev_monitor_filter_add_match_subsystem_devtype(m, "net", NULL) == 0);
    CHECK(udev_monitor_enable_receiving(m) == 0);
    CHECK(udev_monitor_unref(m) == NULL);

    m = udev_monitor_new_from_netlink(u, "kernel");
    CHECK(m != NULL);
    CHECK(udev_monitor_enable_receiving(m) == 0);
    CHECK(udev_monitor_unref(m) == NULL);

    CHECK(udev_unref(u) == NULL);
    return 0;
}

static int test_patch1_sys_class_enumeration(void)
{
    struct udev *u = udev_new();
    struct udev_enumerate *e;
    struct udev_list_entry *first, *cur, *other;
    int count = 0, found_lo = 0, found_card = 0, found_usb = 0;

    CHECK(u != NULL);

    /* Net devices have no device node; /sys/class scan must find lo. */
    e = udev_enumerate_new(u);
    CHECK(e != NULL);
    CHECK(udev_enumerate_add_match_subsystem(e, "net") == 0);
    CHECK(udev_enumerate_scan_devices(e) == 0);

    udev_list_entry_foreach(cur, udev_enumerate_get_list_entry(e)) {
        const char *sp = udev_list_entry_get_name(cur);
        struct udev_device *d = udev_device_new_from_syspath(u, sp);

        CHECK(d != NULL);
        CHECK_STREQ(udev_device_get_subsystem(d), "net");
        if (strcmp(udev_device_get_sysname(d), "lo") == 0) {
            found_lo = 1;
        }
        udev_device_unref(d);
        count++;
    }
    udev_enumerate_unref(e);
    CHECK(count > 0);
    CHECK(found_lo == 1);

    /* If host exposes /sys/class/sound/card0, sound enumeration must include it. */
    if (access("/sys/class/sound/card0", F_OK) == 0) {
        e = udev_enumerate_new(u);
        CHECK(e != NULL);
        CHECK(udev_enumerate_add_match_subsystem(e, "sound") == 0);
        CHECK(udev_enumerate_scan_devices(e) == 0);
        udev_list_entry_foreach(cur, udev_enumerate_get_list_entry(e)) {
            struct udev_device *d = udev_device_new_from_syspath(u, udev_list_entry_get_name(cur));
            CHECK(d != NULL);
            if (strcmp(udev_device_get_sysname(d), "card0") == 0) {
                found_card = 1;
            }
            udev_device_unref(d);
        }
        udev_enumerate_unref(e);
        CHECK(found_card == 1);
    }

    /* /sys/dev/char USB devices (not in /sys/class) must still be enumerated. */
    if (access("/sys/bus/usb/devices/usb1", F_OK) == 0) {
        e = udev_enumerate_new(u);
        CHECK(e != NULL);
        CHECK(udev_enumerate_add_match_subsystem(e, "usb") == 0);
        CHECK(udev_enumerate_scan_devices(e) == 0);
        udev_list_entry_foreach(cur, udev_enumerate_get_list_entry(e)) {
            found_usb++;
        }
        udev_enumerate_unref(e);
        CHECK(found_usb > 0);
    }

    /* Full scan must return devices with zero duplicate syspaths. */
    e = udev_enumerate_new(u);
    CHECK(e != NULL);
    CHECK(udev_enumerate_scan_devices(e) == 0);
    first = udev_enumerate_get_list_entry(e);
    CHECK(first != NULL);

    for (cur = first; cur; cur = udev_list_entry_get_next(cur)) {
        const char *name = udev_list_entry_get_name(cur);
        for (other = udev_list_entry_get_next(cur); other; other = udev_list_entry_get_next(other)) {
            CHECK(strcmp(name, udev_list_entry_get_name(other)) != 0);
        }
    }

    udev_enumerate_unref(e);
    udev_unref(u);
    return 0;
}

static int test_patch2_sound_initialized_synthetic(void)
{
    char root[] = "/tmp/plugd-test-snd-XXXXXX";
    char p[PATH_MAX], target[PATH_MAX];
    struct udev *u;
    struct udev_device *d;
    char uevent_buf[] =
        "ACTION=add\0"
        "DEVPATH=/devices/virtual/sound/controlC0\0"
        "SUBSYSTEM=sound\0"
        "SEQNUM=42\0";

    CHECK(mkdtemp(root) != NULL);

    CHECK(make_path(p, sizeof(p), root, "subsystems/sound") == 0);
    CHECK(mkdir_p(p) == 0);

    /* Initialized sound card: card0 with controlC0 and pcmC0D0p. */
    CHECK(make_path(p, sizeof(p), root, "devices/sound/card0/controlC0") == 0);
    CHECK(mkdir_p(p) == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/sound/card0/pcmC0D0p") == 0);
    CHECK(mkdir_p(p) == 0);
    /* Uninitialized sound card: card9 with no controlC9. */
    CHECK(make_path(p, sizeof(p), root, "devices/sound/card9") == 0);
    CHECK(mkdir_p(p) == 0);
    /* Virtual sound device: seq. */
    CHECK(make_path(p, sizeof(p), root, "devices/sound/seq") == 0);
    CHECK(mkdir_p(p) == 0);

    CHECK(make_path(target, sizeof(target), root, "subsystems/sound") == 0);

    CHECK(make_path(p, sizeof(p), root, "devices/sound/card0/uevent") == 0);
    CHECK(write_text(p, "") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/sound/card0/subsystem") == 0);
    CHECK(symlink(target, p) == 0);

    CHECK(make_path(p, sizeof(p), root, "devices/sound/card0/controlC0/uevent") == 0);
    CHECK(write_text(p, "MAJOR=116\nMINOR=0\nDEVNAME=snd/controlC0\n") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/sound/card0/controlC0/subsystem") == 0);
    CHECK(symlink(target, p) == 0);

    CHECK(make_path(p, sizeof(p), root, "devices/sound/card0/pcmC0D0p/uevent") == 0);
    CHECK(write_text(p, "MAJOR=116\nMINOR=1\nDEVNAME=snd/pcmC0D0p\n") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/sound/card0/pcmC0D0p/subsystem") == 0);
    CHECK(symlink(target, p) == 0);

    CHECK(make_path(p, sizeof(p), root, "devices/sound/card9/uevent") == 0);
    CHECK(write_text(p, "") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/sound/card9/subsystem") == 0);
    CHECK(symlink(target, p) == 0);

    CHECK(make_path(p, sizeof(p), root, "devices/sound/seq/uevent") == 0);
    CHECK(write_text(p, "MAJOR=116\nMINOR=1\nDEVNAME=snd/seq\n") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/sound/seq/subsystem") == 0);
    CHECK(symlink(target, p) == 0);

    u = udev_new();
    CHECK(u != NULL);

    CHECK(make_path(p, sizeof(p), root, "devices/sound/card0") == 0);
    d = udev_device_new_from_syspath(u, p);
    CHECK(d != NULL);
    CHECK_STREQ(udev_device_get_property_value(d, "SOUND_INITIALIZED"), "1");
    udev_device_unref(d);

    CHECK(make_path(p, sizeof(p), root, "devices/sound/card0/controlC0") == 0);
    d = udev_device_new_from_syspath(u, p);
    CHECK(d != NULL);
    CHECK_STREQ(udev_device_get_property_value(d, "SOUND_INITIALIZED"), "1");
    udev_device_unref(d);

    CHECK(make_path(p, sizeof(p), root, "devices/sound/card0/pcmC0D0p") == 0);
    d = udev_device_new_from_syspath(u, p);
    CHECK(d != NULL);
    CHECK(udev_device_get_property_value(d, "SOUND_INITIALIZED") == NULL);
    udev_device_unref(d);

    CHECK(make_path(p, sizeof(p), root, "devices/sound/card9") == 0);
    d = udev_device_new_from_syspath(u, p);
    CHECK(d != NULL);
    CHECK(udev_device_get_property_value(d, "SOUND_INITIALIZED") == NULL);
    udev_device_unref(d);

    CHECK(make_path(p, sizeof(p), root, "devices/sound/seq") == 0);
    d = udev_device_new_from_syspath(u, p);
    CHECK(d != NULL);
    CHECK(udev_device_get_property_value(d, "SOUND_INITIALIZED") == NULL);
    udev_device_unref(d);

    d = udev_device_new_from_uevent(u, uevent_buf, sizeof(uevent_buf) - 1);
    CHECK(d != NULL);
    CHECK_STREQ(udev_device_get_property_value(d, "SOUND_INITIALIZED"), "1");
    udev_device_unref(d);

    udev_unref(u);
    rm_rf(root);
    return 0;
}

static int test_patch2_sound_initialized_live(void)
{
    struct udev *u = udev_new();
    struct udev_enumerate *e = udev_enumerate_new(u);
    struct udev_list_entry *cur;

    CHECK(u != NULL && e != NULL);
    CHECK(udev_enumerate_add_match_subsystem(e, "sound") == 0);
    CHECK(udev_enumerate_scan_devices(e) == 0);

    udev_list_entry_foreach(cur, udev_enumerate_get_list_entry(e)) {
        const char *sp = udev_list_entry_get_name(cur);
        struct udev_device *d = udev_device_new_from_syspath(u, sp);
        const char *name;

        CHECK(d != NULL);
        name = udev_device_get_sysname(d);
        CHECK(name != NULL);

        if (strncmp(name, "card", 4) == 0 && name[4] >= '0' && name[4] <= '9') {
            char ctrl[PATH_MAX];
            int n = snprintf(ctrl, sizeof(ctrl), "%s/controlC%s", sp, name + 4);
            if (n > 0 && (size_t)n < sizeof(ctrl) && access(ctrl, F_OK) == 0) {
                CHECK_STREQ(udev_device_get_property_value(d, "SOUND_INITIALIZED"), "1");
            }
        }
        else if (strncmp(name, "controlC", 8) == 0 && name[8] >= '0' && name[8] <= '9') {
            CHECK_STREQ(udev_device_get_property_value(d, "SOUND_INITIALIZED"), "1");
        }
        else if (strcmp(name, "seq") == 0 || strcmp(name, "timer") == 0) {
            CHECK(udev_device_get_property_value(d, "SOUND_INITIALIZED") == NULL);
        }

        udev_device_unref(d);
    }

    udev_enumerate_unref(e);
    udev_unref(u);
    return 0;
}

static int test_patch3_match_parent_synthetic(void)
{
    char root[] = "/tmp/plugd-test-par-XXXXXX";
    char p[PATH_MAX], sub_a[PATH_MAX], sub_b[PATH_MAX];
    struct udev *u;
    struct udev_device *parent;
    struct udev_enumerate *e;
    struct udev_list_entry *cur;
    int count = 0, got_parent = 0, got_child_a = 0, got_child_b = 0;

    CHECK(mkdtemp(root) != NULL);

    CHECK(make_path(sub_a, sizeof(sub_a), root, "subsystems/busA") == 0);
    CHECK(make_path(sub_b, sizeof(sub_b), root, "subsystems/busB") == 0);
    CHECK(mkdir_p(sub_a) == 0);
    CHECK(mkdir_p(sub_b) == 0);

    CHECK(make_path(p, sizeof(p), root, "devices/dev1/childA") == 0);
    CHECK(mkdir_p(p) == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/dev1/group/childB") == 0);
    CHECK(mkdir_p(p) == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/dev10") == 0);
    CHECK(mkdir_p(p) == 0);

    CHECK(make_path(p, sizeof(p), root, "devices/dev1/uevent") == 0);
    CHECK(write_text(p, "") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/dev1/subsystem") == 0);
    CHECK(symlink(sub_a, p) == 0);

    /* Symlink loop inside subtree must not cause infinite recursion. */
    CHECK(make_path(p, sizeof(p), root, "devices/dev1/loop") == 0);
    CHECK(symlink("../dev1", p) == 0);

    CHECK(make_path(p, sizeof(p), root, "devices/dev1/childA/uevent") == 0);
    CHECK(write_text(p, "") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/dev1/childA/subsystem") == 0);
    CHECK(symlink(sub_b, p) == 0);

    CHECK(make_path(p, sizeof(p), root, "devices/dev1/group/childB/uevent") == 0);
    CHECK(write_text(p, "") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/dev1/group/childB/subsystem") == 0);
    CHECK(symlink(sub_a, p) == 0);

    /* Sibling with shared prefix dev1* must NOT be matched. */
    CHECK(make_path(p, sizeof(p), root, "devices/dev10/uevent") == 0);
    CHECK(write_text(p, "") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/dev10/subsystem") == 0);
    CHECK(symlink(sub_a, p) == 0);

    u = udev_new();
    CHECK(u != NULL);

    CHECK(udev_enumerate_add_match_parent(NULL, NULL) < 0);
    e = udev_enumerate_new(u);
    CHECK(e != NULL);
    CHECK(udev_enumerate_add_match_parent(e, NULL) < 0);

    CHECK(make_path(p, sizeof(p), root, "devices/dev1") == 0);
    parent = udev_device_new_from_syspath(u, p);
    CHECK(parent != NULL);

    CHECK(udev_enumerate_add_match_parent(e, parent) == 0);
    CHECK(udev_enumerate_scan_devices(e) == 0);

    udev_list_entry_foreach(cur, udev_enumerate_get_list_entry(e)) {
        const char *sp = udev_list_entry_get_name(cur);
        if (strstr(sp, "/dev10") != NULL) {
            fprintf(stderr, "FAIL: matched sibling prefix collision %s\n", sp);
            udev_enumerate_unref(e);
            udev_device_unref(parent);
            udev_unref(u);
            rm_rf(root);
            return 1;
        }
        if (strcmp(sp, udev_device_get_syspath(parent)) == 0) {
            got_parent = 1;
        }
        else if (strstr(sp, "/dev1/childA") != NULL) {
            got_child_a = 1;
        }
        else if (strstr(sp, "/dev1/group/childB") != NULL) {
            got_child_b = 1;
        }
        count++;
    }
    udev_enumerate_unref(e);
    CHECK(count == 3);
    CHECK(got_parent == 1);
    CHECK(got_child_a == 1);
    CHECK(got_child_b == 1);

    /* Combine match_parent with match_subsystem. */
    e = udev_enumerate_new(u);
    CHECK(e != NULL);
    CHECK(udev_enumerate_add_match_parent(e, parent) == 0);
    CHECK(udev_enumerate_add_match_subsystem(e, "busB") == 0);
    CHECK(udev_enumerate_scan_devices(e) == 0);
    count = 0;
    udev_list_entry_foreach(cur, udev_enumerate_get_list_entry(e)) {
        CHECK(strstr(udev_list_entry_get_name(cur), "/dev1/childA") != NULL);
        count++;
    }
    udev_enumerate_unref(e);
    CHECK(count == 1);

    udev_device_unref(parent);
    udev_unref(u);
    rm_rf(root);
    return 0;
}

static int test_patch3_match_parent_live(void)
{
    struct udev *u = udev_new();
    struct udev_device *parent = NULL;
    struct udev_enumerate *e;
    struct udev_list_entry *cur;
    const char *parent_sp;
    size_t plen;
    int count = 0, found_self = 0;

    CHECK(u != NULL);

    if (access("/sys/class/sound/card0", F_OK) == 0) {
        parent = udev_device_new_from_syspath(u, "/sys/class/sound/card0");
    }
    else if (access("/sys/bus/usb/devices/usb1", F_OK) == 0) {
        parent = udev_device_new_from_syspath(u, "/sys/bus/usb/devices/usb1");
    }

    if (!parent) {
        udev_unref(u);
        return 0;
    }

    parent_sp = udev_device_get_syspath(parent);
    CHECK(parent_sp != NULL);
    plen = strlen(parent_sp);

    e = udev_enumerate_new(u);
    CHECK(e != NULL);
    CHECK(udev_enumerate_add_match_parent(e, parent) == 0);
    CHECK(udev_enumerate_scan_devices(e) == 0);

    udev_list_entry_foreach(cur, udev_enumerate_get_list_entry(e)) {
        const char *sp = udev_list_entry_get_name(cur);
        CHECK(strncmp(sp, parent_sp, plen) == 0);
        CHECK(sp[plen] == '\0' || sp[plen] == '/');
        if (sp[plen] == '\0') {
            found_self = 1;
        }
        count++;
    }

    CHECK(found_self == 1);
    CHECK(count >= 2);

    udev_enumerate_unref(e);
    udev_device_unref(parent);
    udev_unref(u);
    return 0;
}

static int test_patch4_id_seat(void)
{
    struct udev *u = udev_new();
    struct udev_device *d;
    struct udev_enumerate *e;
    struct udev_list_entry *cur;
    int count = 0;
    char ue_default[] =
        "ACTION=add\0"
        "DEVPATH=/devices/virtual/net/dummy0\0"
        "SUBSYSTEM=net\0"
        "SEQNUM=10\0";
    char ue_explicit[] =
        "ACTION=add\0"
        "DEVPATH=/devices/virtual/net/dummy1\0"
        "SUBSYSTEM=net\0"
        "SEQNUM=11\0"
        "ID_SEAT=seat1\0";

    CHECK(u != NULL);

    d = udev_device_new_from_syspath(u, "/sys/class/net/lo");
    CHECK(d != NULL);
    CHECK_STREQ(udev_device_get_property_value(d, "ID_SEAT"), "seat0");
    udev_device_unref(d);

    e = udev_enumerate_new(u);
    CHECK(e != NULL);
    CHECK(udev_enumerate_add_match_subsystem(e, "net") == 0);
    CHECK(udev_enumerate_add_match_property(e, "ID_SEAT", "seat0") == 0);
    CHECK(udev_enumerate_scan_devices(e) == 0);
    udev_list_entry_foreach(cur, udev_enumerate_get_list_entry(e)) {
        count++;
    }
    udev_enumerate_unref(e);
    CHECK(count > 0);

    d = udev_device_new_from_uevent(u, ue_default, sizeof(ue_default) - 1);
    CHECK(d != NULL);
    CHECK_STREQ(udev_device_get_property_value(d, "ID_SEAT"), "seat0");
    udev_device_unref(d);

    d = udev_device_new_from_uevent(u, ue_explicit, sizeof(ue_explicit) - 1);
    CHECK(d != NULL);
    CHECK_STREQ(udev_device_get_property_value(d, "ID_SEAT"), "seat1");
    udev_device_unref(d);

    udev_unref(u);
    return 0;
}

static int test_patch5_usb_id_synthetic(void)
{
    char root[] = "/tmp/plugd-test-usb-XXXXXX";
    char p[PATH_MAX], sub_usb[PATH_MAX], sub_input[PATH_MAX], drv_hid[PATH_MAX];
    struct udev *u;
    struct udev_device *d;

    CHECK(mkdtemp(root) != NULL);

    CHECK(make_path(sub_usb, sizeof(sub_usb), root, "subsystems/usb") == 0);
    CHECK(make_path(sub_input, sizeof(sub_input), root, "subsystems/input") == 0);
    CHECK(make_path(drv_hid, sizeof(drv_hid), root, "drivers/usbhid") == 0);
    CHECK(mkdir_p(sub_usb) == 0);
    CHECK(mkdir_p(sub_input) == 0);
    CHECK(mkdir_p(drv_hid) == 0);

    /* Full USB device -> interface -> input/event0. */
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/1-1:1.0/input/event0") == 0);
    CHECK(mkdir_p(p) == 0);
    /* Minimal USB device without string descriptors. */
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-2") == 0);
    CHECK(mkdir_p(p) == 0);
    /* Non-USB device. */
    CHECK(make_path(p, sizeof(p), root, "devices/nonusb") == 0);
    CHECK(mkdir_p(p) == 0);

    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/uevent") == 0);
    CHECK(write_text(p, "DEVTYPE=usb_device\n") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/subsystem") == 0);
    CHECK(symlink(sub_usb, p) == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/idVendor") == 0);
    CHECK(write_text(p, "1234\n") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/idProduct") == 0);
    CHECK(write_text(p, "abcd\n") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/bcdDevice") == 0);
    CHECK(write_text(p, "0102\n") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/manufacturer") == 0);
    CHECK(write_text(p, "Acme Corp \n") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/product") == 0);
    CHECK(write_text(p, "Widget Pro:2\n") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/serial") == 0);
    CHECK(write_text(p, "SN-001\n") == 0);

    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/1-1:1.0/uevent") == 0);
    CHECK(write_text(p, "DEVTYPE=usb_interface\n") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/1-1:1.0/subsystem") == 0);
    CHECK(symlink(sub_usb, p) == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/1-1:1.0/driver") == 0);
    CHECK(symlink(drv_hid, p) == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/1-1:1.0/bInterfaceNumber") == 0);
    CHECK(write_text(p, "01\n") == 0);

    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/1-1:1.0/input/event0/uevent") == 0);
    CHECK(write_text(p, "MAJOR=13\nMINOR=64\nDEVNAME=input/event0\n") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/1-1:1.0/input/event0/subsystem") == 0);
    CHECK(symlink(sub_input, p) == 0);

    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-2/uevent") == 0);
    CHECK(write_text(p, "DEVTYPE=usb_device\n") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-2/subsystem") == 0);
    CHECK(symlink(sub_usb, p) == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-2/idVendor") == 0);
    CHECK(write_text(p, "beef\n") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-2/idProduct") == 0);
    CHECK(write_text(p, "0042\n") == 0);

    CHECK(make_path(p, sizeof(p), root, "devices/nonusb/uevent") == 0);
    CHECK(write_text(p, "") == 0);
    CHECK(make_path(p, sizeof(p), root, "devices/nonusb/subsystem") == 0);
    CHECK(symlink(sub_input, p) == 0);

    u = udev_new();
    CHECK(u != NULL);

    /* USB device itself. */
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1") == 0);
    d = udev_device_new_from_syspath(u, p);
    CHECK(d != NULL);
    CHECK_STREQ(udev_device_get_property_value(d, "ID_BUS"), "usb");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_VENDOR_ID"), "1234");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_MODEL_ID"), "abcd");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_REVISION"), "0102");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_VENDOR"), "Acme_Corp");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_VENDOR_ENC"), "Acme\\x20Corp");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_MODEL"), "Widget_Pro_2");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_MODEL_ENC"), "Widget\\x20Pro:2");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_SERIAL_SHORT"), "SN-001");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_SERIAL"), "Acme_Corp_Widget_Pro_2_SN-001");
    CHECK(udev_device_get_property_value(d, "ID_USB_INTERFACE_NUM") == NULL);
    udev_device_unref(d);

    /* Grandchild input device inherits USB device + interface properties. */
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-1/1-1:1.0/input/event0") == 0);
    d = udev_device_new_from_syspath(u, p);
    CHECK(d != NULL);
    CHECK_STREQ(udev_device_get_property_value(d, "ID_BUS"), "usb");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_VENDOR_ID"), "1234");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_MODEL_ID"), "abcd");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_VENDOR"), "Acme_Corp");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_MODEL"), "Widget_Pro_2");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_SERIAL"), "Acme_Corp_Widget_Pro_2_SN-001");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_USB_INTERFACE_NUM"), "01");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_USB_DRIVER"), "usbhid");
    udev_device_unref(d);

    /* Minimal USB device falls back to hex IDs. */
    CHECK(make_path(p, sizeof(p), root, "devices/usb1/1-2") == 0);
    d = udev_device_new_from_syspath(u, p);
    CHECK(d != NULL);
    CHECK_STREQ(udev_device_get_property_value(d, "ID_BUS"), "usb");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_VENDOR_ID"), "beef");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_MODEL_ID"), "0042");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_VENDOR"), "beef");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_MODEL"), "0042");
    CHECK_STREQ(udev_device_get_property_value(d, "ID_SERIAL"), "beef_0042");
    CHECK(udev_device_get_property_value(d, "ID_SERIAL_SHORT") == NULL);
    CHECK(udev_device_get_property_value(d, "ID_REVISION") == NULL);
    udev_device_unref(d);

    /* Non-USB device must not receive USB ID properties. */
    CHECK(make_path(p, sizeof(p), root, "devices/nonusb") == 0);
    d = udev_device_new_from_syspath(u, p);
    CHECK(d != NULL);
    CHECK(udev_device_get_property_value(d, "ID_BUS") == NULL);
    CHECK(udev_device_get_property_value(d, "ID_VENDOR_ID") == NULL);
    CHECK(udev_device_get_property_value(d, "ID_MODEL_ID") == NULL);
    udev_device_unref(d);

    udev_unref(u);
    rm_rf(root);
    return 0;
}

static int test_patch5_usb_id_live(void)
{
    struct udev *u = udev_new();
    struct udev_enumerate *e = udev_enumerate_new(u);
    struct udev_list_entry *cur;
    int checked = 0;

    CHECK(u != NULL && e != NULL);
    CHECK(udev_enumerate_add_match_subsystem(e, "usb") == 0);
    CHECK(udev_enumerate_scan_devices(e) == 0);

    udev_list_entry_foreach(cur, udev_enumerate_get_list_entry(e)) {
        const char *sp = udev_list_entry_get_name(cur);
        struct udev_device *d = udev_device_new_from_syspath(u, sp);
        const char *vid, *pid;

        CHECK(d != NULL);
        vid = udev_device_get_sysattr_value(d, "idVendor");
        pid = udev_device_get_sysattr_value(d, "idProduct");
        if (vid && pid) {
            CHECK_STREQ(udev_device_get_property_value(d, "ID_BUS"), "usb");
            CHECK_STREQ(udev_device_get_property_value(d, "ID_VENDOR_ID"), vid);
            CHECK_STREQ(udev_device_get_property_value(d, "ID_MODEL_ID"), pid);
            CHECK(udev_device_get_property_value(d, "ID_VENDOR") != NULL);
            CHECK(udev_device_get_property_value(d, "ID_MODEL") != NULL);
            CHECK(udev_device_get_property_value(d, "ID_SERIAL") != NULL);
            checked++;
        }
        udev_device_unref(d);
    }

    if (access("/sys/bus/usb/devices/usb1", F_OK) == 0) {
        CHECK(checked > 0);
    }

    udev_enumerate_unref(e);
    udev_unref(u);
    return 0;
}

static int test_usb_ids_disabled(void)
{
    struct udev *u = udev_new();
    struct udev_hwdb *hwdb = udev_hwdb_new(u);

    CHECK(u != NULL && hwdb != NULL);
    CHECK(udev_hwdb_get_properties_list_entry(hwdb, "usb:v046DpC34B", 0) == NULL);
    CHECK(udev_hwdb_get_properties_list_entry(hwdb, "usb:v046D", 0) == NULL);
    CHECK(udev_hwdb_unref(hwdb) == NULL);
    CHECK(udev_unref(u) == NULL);
    return 0;
}

int main(void)
{
    run_test("core_lifecycle", test_core_lifecycle);
    run_test("patch1_sys_class_enumeration", test_patch1_sys_class_enumeration);
    run_test("patch2_sound_initialized_synthetic", test_patch2_sound_initialized_synthetic);
    run_test("patch2_sound_initialized_live", test_patch2_sound_initialized_live);
    run_test("patch3_match_parent_synthetic", test_patch3_match_parent_synthetic);
    run_test("patch3_match_parent_live", test_patch3_match_parent_live);
    run_test("patch4_id_seat", test_patch4_id_seat);
    run_test("patch5_usb_id_synthetic", test_patch5_usb_id_synthetic);
    run_test("patch5_usb_id_live", test_patch5_usb_id_live);
    run_test("usb_ids_disabled", test_usb_ids_disabled);

    printf("summary: %d run, %d failed\n", tests_run, tests_failed);
    return tests_failed ? 1 : 0;
}
