/* Included by naive-test.c. Use real Raw keyboard/mouse backends and the
   shared HID manager, with deterministic discovery and packet sources. */
#include "geninput/ri.h"
#include "geninput/mouse.h"
#include "util/str.h"

static unsigned raw_list_calls, raw_name_reads, raw_opens;
static RAWINPUT raw_packet;

static UINT WINAPI raw_test_list(RAWINPUTDEVICELIST *list, UINT *count, UINT size)
{
    assert(size == sizeof(*list));
    ++raw_list_calls;
    if (!list) {
        *count = raw_list_calls == 1 ? 1 : 5;
        return 0;
    }
    if (raw_list_calls == 2) {
        assert(*count == 1);
        *count = 5;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return (UINT) -1;
    }
    assert(*count == 5);
    list[0] = (RAWINPUTDEVICELIST) {(HANDLE) 1, RIM_TYPEKEYBOARD};
    list[1] = (RAWINPUTDEVICELIST) {(HANDLE) 2, RIM_TYPEMOUSE};
    list[2] = (RAWINPUTDEVICELIST) {(HANDLE) 3, RIM_TYPEHID};
    list[3] = (RAWINPUTDEVICELIST) {(HANDLE) 4, RIM_TYPEKEYBOARD};
    list[4] = (RAWINPUTDEVICELIST) {(HANDLE) 5, RIM_TYPEKEYBOARD};
    return 4; /* Shrunk since the second count query. */
}

static UINT WINAPI raw_test_info(HANDLE device, UINT selector, void *data, UINT *size)
{
    if (selector == RIDI_DEVICEINFO) {
        RID_DEVICE_INFO *info = data;
        assert(*size == sizeof(*info) && info->cbSize == sizeof(*info));
        info->dwType = device == (HANDLE) 3 ? RIM_TYPEHID : RIM_TYPEKEYBOARD;
        return sizeof(*info);
    }
    assert(selector == RIDI_DEVICENAME);
    assert(device != (HANDLE) 3 && device != (HANDLE) 5);
    const wchar_t *name = device == (HANDLE) 2 ? L"raw-mouse" :
        device == (HANDLE) 4 ? L"" : device == (HANDLE) 7 ?
        L"bemanitools:keyboard:naive" : L"raw-keyboard";
    UINT chars = (UINT) wcslen(name) + 1;
    if (!data) {
        *size = chars;
        return 0;
    }
    assert(device != (HANDLE) 4 && *size >= chars);
    ++raw_name_reads;
    wcscpy(data, name);
    return chars;
}

static BOOL WINAPI raw_test_register(const RAWINPUTDEVICE *filter, UINT count, UINT size)
{
    assert(count == 3 && size == sizeof(*filter));
    for (UINT i = 0; i < count; i++) {
        assert(filter[i].dwFlags == (filter[i].hwndTarget ?
            RIDEV_INPUTSINK | RIDEV_DEVNOTIFY : RIDEV_REMOVE));
    }
    return TRUE;
}

static UINT WINAPI raw_test_packet(HRAWINPUT msg, UINT selector, void *data,
                                  UINT *size, UINT header_size)
{
    assert(selector == RID_INPUT && *size == sizeof(raw_packet));
    assert(header_size == sizeof(raw_packet.header));
    memcpy(data, &raw_packet, sizeof(raw_packet));
    return sizeof(raw_packet);
}

static wchar_t *raw_test_name(const GUID *guid, const char *node)
{
    ++raw_opens;
    return wstr_dup(L"test");
}

#undef LOG_MODULE
#define hid_ri_init_name raw_test_name
#include "geninput/kbd.c"
#undef LOG_MODULE
#include "geninput/mouse.c"
#undef LOG_MODULE
#undef hid_ri_init_name
#define LOG_MODULE "raw-input-test"

#define GetRawInputDeviceList raw_test_list
#define GetRawInputDeviceInfoW raw_test_info
#define GetRawInputData raw_test_packet
#define RegisterRawInputDevices raw_test_register
#include "geninput/ri.c"
#undef RegisterRawInputDevices
#undef GetRawInputData
#undef GetRawInputDeviceInfoW
#undef GetRawInputDeviceList

static void test_raw_input(void)
{
    int32_t value;
    hid_mgr_init();
    ri_init((HWND) 1);
    struct hid_stub *kbd = hid_mgr_get_named_stub("raw-keyboard");
    struct hid_stub *mouse = hid_mgr_get_named_stub("raw-mouse");
    struct hid_stub *naive = hid_mgr_get_named_stub(KBD_NAIVE_DEV_NODE);
    assert(raw_list_calls == 4 && raw_name_reads == 2 && raw_opens == 2);
    raw_packet.header.dwType = RIM_TYPEKEYBOARD;
    raw_packet.header.hDevice = (HANDLE) 1;
    raw_packet.data.keyboard.MakeCode = 30;
    ri_handle_msg(NULL);
    assert(hid_stub_get_value(kbd, 30, &value) && value);
    for (int i = 0; i < 100; i++) {
        ri_device_change(GIDC_ARRIVAL, (HANDLE) 1);
        ri_device_change(GIDC_ARRIVAL, (HANDLE) 3);
        ri_device_change(GIDC_ARRIVAL, (HANDLE) 4);
    }
    assert(raw_list_calls == 4 && raw_name_reads == 2 && raw_opens == 2);
    assert(hid_stub_get_value(kbd, 30, &value) && value);
    ri_device_change(GIDC_REMOVAL, (HANDLE) 1);
    assert(!hid_stub_is_attached(kbd));
    ri_device_change(GIDC_ARRIVAL, (HANDLE) 6);
    assert(hid_stub_get_value(kbd, 30, &value) && !value);
    ri_handle_msg(NULL); /* queued packet for the removed handle */
    assert(hid_stub_get_value(kbd, 30, &value) && !value);
    raw_packet.header.hDevice = (HANDLE) 6;
    ri_handle_msg(NULL);
    assert(hid_stub_get_value(kbd, 30, &value) && value);
    raw_packet.data.keyboard.Flags = RI_KEY_BREAK;
    ri_handle_msg(NULL);
    assert(hid_stub_get_value(kbd, 30, &value) && !value);

    /* Replacement arrives first. The previous handle's removal and
       queued packets must no longer change the rebound keyboard. */
    ri_device_change(GIDC_ARRIVAL, (HANDLE) 8);
    ri_device_change(GIDC_REMOVAL, (HANDLE) 6);
    raw_packet.header.hDevice = (HANDLE) 8;
    raw_packet.data.keyboard.Flags = 0;
    ri_handle_msg(NULL);
    raw_packet.header.hDevice = (HANDLE) 6;
    raw_packet.data.keyboard.Flags = RI_KEY_BREAK;
    ri_handle_msg(NULL);
    assert(hid_stub_get_value(kbd, 30, &value) && value);

    /* A hotplug must not overwrite another backend on the same key. */
    ri_device_change(GIDC_ARRIVAL, (HANDLE) 7);
    ri_device_change(GIDC_REMOVAL, (HANDLE) 7);
    assert(hid_stub_is_attached(naive));
    memset(&raw_packet, 0, sizeof(raw_packet));
    raw_packet.header.dwType = RIM_TYPEMOUSE;
    raw_packet.header.hDevice = (HANDLE) 2;
    raw_packet.data.mouse.usButtonFlags = RI_MOUSE_BUTTON_1_DOWN;
    ri_handle_msg(NULL);
    assert(hid_stub_get_value(mouse, 0, &value) && value);
    ri_fini();
    assert(!hid_stub_is_attached(mouse) && !hid_stub_is_attached(kbd));
    assert(hid_stub_is_attached(naive));
    hid_mgr_fini();
    puts("PASS: Raw Input count races, empty paths, hotplug, binding and stale packets");
}
