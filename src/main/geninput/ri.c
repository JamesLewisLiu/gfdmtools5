#include <stdlib.h>
#include <string.h>

#include "geninput/hid-mgr.h"
#include "geninput/hid.h"
#include "geninput/kbd.h"
#include "geninput/mouse.h"
#include "geninput/ri.h"

#include "util/defs.h"
#include "util/log.h"
#include "util/mem.h"
#include "util/str.h"

/* Only the message pump edits this table. Stubs survive disconnects so
   stored bindings continue to refer to the same device on reconnection. */
struct ri_handle {
    HANDLE device;
    DWORD type;
    struct hid_stub *stub;
    struct hid_ri *input;
};

static struct ri_handle *ri_handles;
static size_t ri_ndevs;
static bool ri_data_warned;

static size_t ri_find(HANDLE device)
{
    for (size_t i = 0; i < ri_ndevs; i++) {
        if (ri_handles[i].device == device) {
            return i;
        }
    }
    return ri_ndevs;
}

static void ri_remove(size_t i)
{
    struct ri_handle *entry = &ri_handles[i];

    hid_mgr_lock();
    if (hid_stub_owns(entry->stub, (struct hid *) entry->input)) {
        hid_stub_detach(entry->stub);
    }
    hid_mgr_unlock();
    ri_handles[i] = ri_handles[--ri_ndevs];
}

static char *ri_device_name(HANDLE device)
{
    UINT chars = 0;
    char *node = NULL;

    /* Some keyboard/mouse handles only supply the terminating NUL. An
       empty path has no persistent mapping and the data query fails even
       with an oversized buffer. Names are sized in wide characters. */
    if (GetRawInputDeviceInfoW(device, RIDI_DEVICENAME, NULL, &chars) ==
            (UINT) -1 ||
        chars <= 1 || chars > 32768) {
        return NULL;
    }

    wchar_t *name = xcalloc((chars + 1) * sizeof(*name));
    if (GetRawInputDeviceInfoW(device, RIDI_DEVICENAME, name, &chars) !=
            (UINT) -1 &&
        name[0]) {
        /* Retain the existing ANSI device key and legacy NT path fixup. */
        if (name[0] == L'\\' && name[1] == L'?') {
            name[1] = L'\\';
        }
        wstr_narrow(name, &node);
    }
    free(name);
    return node;
}

static void ri_add(HANDLE device, DWORD type)
{
    if (!device || (type != RIM_TYPEKEYBOARD && type != RIM_TYPEMOUSE) ||
        ri_find(device) != ri_ndevs) {
        return;
    }

    char *node = ri_device_name(device);
    if (node == NULL) {
        /* A device may also have disappeared between list and name queries. */
        return;
    }

    /* Creating an input device can enumerate SetupAPI and query the driver.
       Never block the mapper or EAMIO on that work. */
    struct hid_ri *input;
    if (type == RIM_TYPEKEYBOARD) {
        kbd_create(&input, node);
    } else {
        mouse_create(&input, node);
    }

    hid_mgr_lock();
    struct hid_stub *stub = hid_mgr_get_named_stub(node);
    size_t i;
    for (i = 0; i < ri_ndevs; i++) {
        if (ri_handles[i].stub == stub) {
            break;
        }
    }

    /* A replacement can arrive before the old handle's removal notice.
       Never replace a generic HID backend that owns a shared path. */
    bool available = !hid_stub_is_attached(stub) ||
        (i < ri_ndevs && ri_handles[i].type == type &&
         hid_stub_owns(stub, (struct hid *) ri_handles[i].input));
    if (available) {
        input->stub = stub;
        hid_stub_attach(stub, (struct hid *) input);
    }
    hid_mgr_unlock();
    free(node);

    if (!available) {
        hid_close(((struct hid *) input));
        return;
    }
    if (i == ri_ndevs) {
        ri_ndevs++;
        ri_handles = xrealloc(ri_handles, ri_ndevs * sizeof(*ri_handles));
    }
    ri_handles[i] = (struct ri_handle) {device, type, stub, input};
}

static void ri_scan_devices(void)
{
    /* Both list calls use an entry count. A hotplug can change it between
       calls, so retry growth and process only the returned entries. */
    for (unsigned int attempt = 0; attempt < 4; ++attempt) {
        UINT count = 0;
        if (GetRawInputDeviceList(NULL, &count, sizeof(RAWINPUTDEVICELIST)) ==
            (UINT) -1) {
            break;
        }
        if (count == 0) {
            return;
        }
        if (SIZE_MAX / count < sizeof(RAWINPUTDEVICELIST)) {
            break;
        }
        RAWINPUTDEVICELIST *list = xmalloc(count * sizeof(*list));
        UINT capacity = count;
        UINT got = GetRawInputDeviceList(list, &capacity, sizeof(*list));
        if (got == (UINT) -1) {
            DWORD error = GetLastError();
            free(list);
            if (error == ERROR_INSUFFICIENT_BUFFER) {
                continue;
            }
            break;
        }
        if (got <= count) {
            for (UINT i = 0; i < got; i++) {
                ri_add(list[i].hDevice, list[i].dwType);
            }
            free(list);
            return;
        }
        free(list);
    }
    log_warning("Raw Input list unavailable; waiting for device arrivals");
}

void ri_device_change(WPARAM change, HANDLE device)
{
    size_t i = ri_find(device);
    if (change == GIDC_REMOVAL && i < ri_ndevs) {
        ri_remove(i);
    } else if (change == GIDC_ARRIVAL && device && i == ri_ndevs) {
        RID_DEVICE_INFO info = {0};
        UINT size = sizeof(info);
        info.cbSize = size;
        if (GetRawInputDeviceInfoW(device, RIDI_DEVICEINFO, &info, &size) !=
            (UINT) -1) {
            ri_add(device, info.dwType);
        }
    }
}

void ri_handle_msg(HRAWINPUT msg)
{
    RAWINPUT ri;
    UINT size = sizeof(ri);
    UINT bytes = GetRawInputData(msg, RID_INPUT, &ri, &size, sizeof(ri.header));

    if (bytes == (UINT) -1) {
        if (!ri_data_warned) {
            ri_data_warned = true;
            log_warning("GetRawInputData failed: %08x (further failures suppressed)",
                        (unsigned int) GetLastError());
        }
        return;
    }
    if (bytes < sizeof(ri.header) ||
        (ri.header.dwType != RIM_TYPEKEYBOARD && ri.header.dwType != RIM_TYPEMOUSE)) {
        return;
    }
    size_t payload = ri.header.dwType == RIM_TYPEKEYBOARD ?
        sizeof(ri.data.keyboard) : sizeof(ri.data.mouse);
    if (bytes < offsetof(RAWINPUT, data) + payload) {
        return;
    }

    size_t i = ri_find(ri.header.hDevice);
    if (i < ri_ndevs && ri.header.dwType == ri_handles[i].type) {
        struct ri_handle *entry = &ri_handles[i];
        hid_mgr_lock();
        if (hid_stub_owns(entry->stub, (struct hid *) entry->input))
            hid_ri_handle_event(entry->input, &ri);
        hid_mgr_unlock();
    }

    /* Anonymous keyboards can still drive GetAsyncKeyState. Never turn
       this hint into a synthetic press or overwrite a Raw keyboard. */
    if (ri.header.dwType == RIM_TYPEKEYBOARD) {
        UINT vk = ri.data.keyboard.VKey;
        hid_notify_key(vk);
        if (vk == VK_SHIFT)
            hid_notify_key(ri.data.keyboard.MakeCode == 0x36 ? VK_RSHIFT : VK_LSHIFT);
        if (vk == VK_CONTROL)
            hid_notify_key((ri.data.keyboard.Flags & RI_KEY_E0) ? VK_RCONTROL : VK_LCONTROL);
        if (vk == VK_MENU)
            hid_notify_key((ri.data.keyboard.Flags & RI_KEY_E0) ? VK_RMENU : VK_LMENU);
    }
}

static bool ri_register(HWND target, DWORD flags)
{
    const RAWINPUTDEVICE filters[] = {
        {KBD_DEVICE_USAGE_KEYBOARD >> 16, (uint16_t) KBD_DEVICE_USAGE_KEYBOARD,
         flags, target},
        {KBD_DEVICE_USAGE_KEYPAD >> 16, (uint16_t) KBD_DEVICE_USAGE_KEYPAD,
         flags, target},
        {MOUSE_DEVICE_USAGE >> 16, (uint16_t) MOUSE_DEVICE_USAGE, flags, target},
    };
    return RegisterRawInputDevices(filters, lengthof(filters), sizeof(filters[0]));
}

void ri_init(HWND hwnd)
{
    ri_data_warned = false;
    if (!ri_register(hwnd, RIDEV_INPUTSINK | RIDEV_DEVNOTIFY)) {
        log_fatal("RegisterRawInputDevices failed: %08x",
                  (unsigned int) GetLastError());
    }
    ri_scan_devices();
}

void ri_fini(void)
{
    if (!ri_register(NULL, RIDEV_REMOVE)) {
        log_warning("RegisterRawInputDevices(RIDEV_REMOVE) failed: %08x",
                    (unsigned int) GetLastError());
    }
    while (ri_ndevs) {
        ri_remove(ri_ndevs - 1);
    }
    free(ri_handles);
    ri_handles = NULL;
}
