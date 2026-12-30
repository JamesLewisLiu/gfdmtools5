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
    mapper_inst = mapper_impl_create();
    assert(!open_input_event(false));
    struct mapped_action map = {.hid = naive, .control_no = 'A',
        .value_min = 1, .value_max = 1};
    mapper_impl_set_action_map(mapper_inst, 0, 0, 3, &map);
    map.hid = kbd;
    map.control_no = 30;
    mapper_impl_set_action_map(mapper_inst, 1, 0, 4, &map);
    map.hid = mouse;
    map.control_no = 0;
    mapper_impl_set_action_map(mapper_inst, 2, 0, 5, &map);
    HANDLE wake = open_input_event(false);
    assert(wake && WaitForSingleObject(wake, 0) == WAIT_TIMEOUT);

    /* Devices without stable names cannot get a per-device Raw mapping.
       Their virtual keys can still wake Naive, whose actual state always
       comes from GetAsyncKeyState, including while in the background. */
    raw_packet.header.dwType = RIM_TYPEKEYBOARD;
    raw_packet.header.hDevice = (HANDLE) 4;
    raw_packet.data.keyboard.VKey = 'B';
    ri_handle_msg(NULL);
    assert(WaitForSingleObject(wake, 0) == WAIT_TIMEOUT);
    raw_packet.data.keyboard.VKey = 'A';
    for (int i = 0; i < 100; ++i)
        ri_handle_msg(NULL);
    assert(WaitForSingleObject(wake, 0) == WAIT_OBJECT_0);
    assert(WaitForSingleObject(wake, 0) == WAIT_TIMEOUT);
    assert(mapper_impl_update(mapper_inst) == 0);
    test_keys['A'] = (SHORT) 0x8000;
    assert(mapper_impl_update(mapper_inst) == 8);
    test_keys['A'] = 0;
    raw_packet.header.hDevice = NULL;
    raw_packet.data.keyboard.Flags = RI_KEY_BREAK;
    ri_handle_msg(NULL);
    assert(WaitForSingleObject(wake, 0) == WAIT_OBJECT_0);
    assert(mapper_impl_update(mapper_inst) == 0);

    /* A Raw binding uses its own handle and scan code, not the VK. */
    raw_packet.data.keyboard.VKey = 'B';
    raw_packet.data.keyboard.Flags = 0;
    raw_packet.data.keyboard.MakeCode = 31;
    raw_packet.header.hDevice = (HANDLE) 1;
    ri_handle_msg(NULL);
    assert(WaitForSingleObject(wake, 0) == WAIT_TIMEOUT);
    raw_packet.header.hDevice = (HANDLE) 1;
    raw_packet.data.keyboard.MakeCode = 30;
    ri_handle_msg(NULL);
    assert(hid_stub_get_value(kbd, 30, &value) && value);
    assert(WaitForSingleObject(wake, 0) == WAIT_OBJECT_0);
    ri_handle_msg(NULL); /* No change */
    assert(WaitForSingleObject(wake, 0) == WAIT_TIMEOUT);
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
    assert(WaitForSingleObject(wake, 0) == WAIT_OBJECT_0);
    raw_packet.data.mouse.lLastX = 11;
    ri_handle_msg(NULL);
    assert(WaitForSingleObject(wake, 0) == WAIT_TIMEOUT);
    raw_packet.data.mouse.lLastX = 0;
    raw_packet.data.mouse.usButtonFlags = RI_MOUSE_BUTTON_1_DOWN;
    ri_handle_msg(NULL);
    assert(hid_stub_get_value(mouse, 0, &value) && value);
    assert(WaitForSingleObject(wake, 0) == WAIT_OBJECT_0);

    /* Reopen after a configuration change. Duplicates observe a single
       auto-reset signal and remain valid after manager shutdown. */
    memset(&raw_packet, 0, sizeof(raw_packet));
    raw_packet.header.dwType = RIM_TYPEKEYBOARD;
    raw_packet.data.keyboard.VKey = VK_F1;
    ri_handle_msg(NULL);
    assert(WaitForSingleObject(wake, 0) == WAIT_TIMEOUT);
    HANDLE duplicate = open_input_event(true);
    assert(duplicate && duplicate != wake);
    ri_handle_msg(NULL);
    assert(WaitForSingleObject(duplicate, 0) == WAIT_OBJECT_0);
    assert(WaitForSingleObject(wake, 0) == WAIT_TIMEOUT);
    assert(CloseHandle(duplicate));
    ri_handle_msg(NULL);
    assert(WaitForSingleObject(wake, 0) == WAIT_OBJECT_0);
    /* Relative controls must not be consumed or integrated by probing
       subscriptions. Offline and unavailable axes stay poll-only. */
    mapper_impl_set_nanalogs(mapper_inst, 1);
    struct mapped_analog axis = {mouse, MOUSE_CTL_X};
    assert(mapper_impl_set_analog_map(mapper_inst, 0, &axis));
    assert(!open_input_event(true));
    assert(hid_stub_get_value(mouse, MOUSE_CTL_X, &value) && value == 11);
    hid_notify_key(VK_F1);
    assert(WaitForSingleObject(wake, 0) == WAIT_TIMEOUT);
    axis.hid = hid_mgr_get_named_stub("test:offline-axis");
    assert(mapper_impl_set_analog_map(mapper_inst, 0, &axis));
    assert(!open_input_event(false));
    axis.hid = kbd;
    axis.control_no = SIZE_MAX;
    assert(mapper_impl_set_analog_map(mapper_inst, 0, &axis));
    assert(!open_input_event(false) && hid_stub_is_attached(kbd));
    axis.control_no = 31;
    assert(mapper_impl_set_analog_map(mapper_inst, 0, &axis));
    HANDLE absolute = open_input_event(false);
    assert(absolute);
    hid_notify_control(kbd, 31);
    assert(WaitForSingleObject(absolute, 0) == WAIT_OBJECT_0);
    assert(CloseHandle(absolute));
    mapper_impl_destroy(mapper_inst);
    mapper_inst = NULL;
    ri_fini();
    assert(!hid_stub_is_attached(mouse) && !hid_stub_is_attached(kbd));
    assert(hid_stub_is_attached(naive));
    hid_mgr_fini();
    hid_mgr_init();
    mapper_inst = mapper_impl_create();
    HANDLE next = open_input_event(true);
    assert(next);
    hid_notify_key(VK_RETURN);
    assert(WaitForSingleObject(next, 0) == WAIT_OBJECT_0);
    assert(WaitForSingleObject(wake, 0) == WAIT_TIMEOUT);
    assert(CloseHandle(wake) && CloseHandle(next));
    mapper_impl_destroy(mapper_inst);
    mapper_inst = NULL;
    hid_mgr_fini();
    puts("PASS: auto-reset wake hints, Naive, Raw, poll-only and restart");
    puts("PASS: Raw Input count races, empty paths, hotplug, binding and stale packets");
}
