/* Keep test checks active even with compilers that define NDEBUG at -O2. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <hidsdi.h>

#include "config/snap.h"
#include "geninput/hid-mgr.h"
#include "geninput/kbd-naive.h"
#include "geninput/kbd.h"
#include "geninput/mapper-s11n.h"

static SHORT test_keys[256];
static HWND test_foreground;
static DWORD test_foreground_pid;
static unsigned int test_focus_queries;

static SHORT WINAPI test_get_async_key_state(int vkey)
{
    assert(vkey >= 0 && vkey < 256);

    return test_keys[vkey];
}

HWND WINAPI test_get_foreground_window(void)
{
    test_focus_queries++;
    return test_foreground;
}

DWORD WINAPI test_get_window_thread_process_id(HWND hwnd, DWORD *pid)
{
    test_focus_queries++;
    assert(hwnd == test_foreground);
    *pid = test_foreground_pid;

    return 1;
}

/* Exercise the production backend with deterministic Windows input/focus.
   The real HID manager, mapper, serialization and capture code remain intact.
 */
#define GetAsyncKeyState test_get_async_key_state
#define GetForegroundWindow test_get_foreground_window
#define GetWindowThreadProcessId test_get_window_thread_process_id
#include "geninput/kbd-naive.c"
#undef GetAsyncKeyState
#undef GetForegroundWindow
#undef GetWindowThreadProcessId

static unsigned int test_decodes;

static NTSTATUS NTAPI test_init_report(
    HIDP_REPORT_TYPE type, UCHAR id, PHIDP_PREPARSED_DATA ppd,
    PCHAR bytes, ULONG size)
{
    assert(type == HidP_Input && size == 2);
    bytes[0] = id;
    bytes[1] = 0;
    return HIDP_STATUS_SUCCESS;
}

static NTSTATUS NTAPI test_get_usages(
    HIDP_REPORT_TYPE type, USHORT collection, PUSAGE_AND_PAGE buttons,
    PULONG count, PHIDP_PREPARSED_DATA ppd, PCHAR bytes, ULONG size)
{
    assert(type == HidP_Input && *count == 2 && size == 2);
    test_decodes++;
    buttons[0].UsagePage = 9;
    buttons[0].Usage = collection + 1;
    buttons[1].UsagePage = 7;
    buttons[1].Usage = 1;
    *count = bytes[1];
    /* Exercise failure after the previous collection has been overwritten. */
    return collection == 2 ? HIDP_STATUS_USAGE_NOT_FOUND : HIDP_STATUS_SUCCESS;
}

#define HidP_InitializeReportForID test_init_report
#define HidP_GetUsagesEx test_get_usages
#include "geninput/hid-report-in.c"
#undef HidP_GetUsagesEx
#undef HidP_InitializeReportForID
#undef LOG_MODULE
#include "geninput/hid-meta-in.c"

static void test_report_buttons(void)
{
    struct hid_report_in report;
    uint8_t *next = xmalloc(2);
    int32_t value;

    test_decodes = 0;
    hid_report_in_init(&report, 3, 2, xmalloc(2), 2, NULL);
    assert(hid_report_in_get_bit(&report, NULL, 0, 0x90001, &value) && !value);
    assert(hid_report_in_get_bit(&report, NULL, 0, 0x70001, &value) && !value);
    assert(test_decodes == 1);

    next[0] = 3;
    next[1] = 2;
    assert(hid_report_in_exchange(&report, &next, 2));
    assert(hid_report_in_get_bit(&report, NULL, 0, 0x90001, &value) && value);
    assert(hid_report_in_get_bit(&report, NULL, 0, 0x70001, &value) && value);
    assert(hid_report_in_get_bit(&report, NULL, 0, 0x90002, &value) && !value);
    assert(test_decodes == 2);

    assert(hid_report_in_get_bit(&report, NULL, 1, 0x90002, &value) && value);
    assert(hid_report_in_get_bit(&report, NULL, 1, 0x90001, &value) && !value);
    assert(test_decodes == 3);
    assert(!hid_report_in_get_bit(&report, NULL, 2, 0x90002, &value));
    assert(!hid_report_in_get_bit(&report, NULL, 2, 0x90002, &value));
    assert(hid_report_in_get_bit(&report, NULL, 1, 0x90002, &value) && value);
    assert(test_decodes == 6);

    /* Reuse the original buffer with a shorter list, then release all. */
    next[1] = 1;
    assert(hid_report_in_exchange(&report, &next, 2));
    assert(hid_report_in_get_bit(&report, NULL, 1, 0x70001, &value) && !value);
    assert(hid_report_in_get_bit(&report, NULL, 1, 0x90002, &value) && value);
    next[1] = 0;
    assert(hid_report_in_exchange(&report, &next, 2));
    assert(hid_report_in_get_bit(&report, NULL, 1, 0x90002, &value) && !value);
    assert(test_decodes == 8);
    struct hid_meta_in meta = {.reports = &report, .nreports = 1, .reports_muxed = true};
    bool changed = false;
    next[0] = 3;
    next[1] = 1;
    assert(hid_meta_in_dispatch(&meta, &next, 2, &changed) && changed);
    next[0] = 3;
    next[1] = 1;
    assert(hid_meta_in_dispatch(&meta, &next, 2, &changed) && !changed);
    assert(hid_meta_in_dispatch(&meta, &next, 1, &changed) && changed);
    next[0] = 2;
    assert(!hid_meta_in_dispatch(&meta, &next, 2, &changed));
    hid_report_in_fini(&report);
    free(next);
    puts("PASS: HID report reuse, collections, failed decode and exchange");
}

static void test_reset(void)
{
    memset(test_keys, 0, sizeof(test_keys));
    test_foreground = (HWND) (uintptr_t) 1;
    test_foreground_pid = GetCurrentProcessId();
    test_focus_queries = 0;
}

static int32_t test_read(struct hid_stub *stub, size_t control)
{
    int32_t value;

    assert(hid_stub_get_value(stub, control, &value));

    return value;
}

static void test_keyboard(void)
{
    struct hid_stub *stub;
    struct hid_control controls[KBD_NAIVE_NCONTROLS];
    size_t ncontrols;
    uint32_t usage;
    wchar_t name[64];
    size_t nchars;

    test_reset();
    hid_mgr_init();
    stub = hid_mgr_get_named_stub(KBD_NAIVE_DEV_NODE);
    assert(hid_stub_is_attached(stub));
    assert(hid_stub_get_device_usage(stub, &usage));
    assert(usage == KBD_DEVICE_USAGE_KEYBOARD);
    nchars = lengthof(name);
    assert(hid_stub_get_name(stub, name, &nchars));
    assert(wcsstr(name, L"Naive") != NULL);
    ncontrols = 0;
    assert(hid_stub_get_controls(stub, NULL, &ncontrols));
    assert(ncontrols == KBD_NAIVE_NCONTROLS);
    assert(hid_stub_get_controls(stub, controls, &ncontrols));
    /* Dedicated navigation keys must not acquire keypad HID usages. */
    const UINT navigation[] = {VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN,
        VK_HOME, VK_END, VK_PRIOR, VK_NEXT, VK_INSERT, VK_DELETE};
    const uint32_t usages[] = {0x50, 0x4F, 0x52, 0x51,
        0x4A, 0x4D, 0x4B, 0x4E, 0x49, 0x4C};
    for (size_t i = 0; i < lengthof(navigation); i++) {
        UINT key = navigation[i];
        assert(controls[key].usage == (0x00070000 | usages[i]));
        assert((kbd_naive_scan_code(key) & 0xFF00) == 0xE000);
        test_keys[key] = (SHORT) 0x8000;
        assert(test_read(stub, key) == 1);
        for (UINT num = VK_NUMPAD0; num <= VK_NUMPAD9; num++)
            assert(test_read(stub, num) == 0);
        test_keys[key] = 0;
    }
    assert(controls[VK_NUMPAD0].usage == 0x00070062);
    const UINT arrows[] = {VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN};
    const UINT numbers[] = {VK_NUMPAD4, VK_NUMPAD6, VK_NUMPAD8, VK_NUMPAD2};
    for (size_t i = 0; i < lengthof(arrows); i++) {
        wchar_t arrow_name[64], number_name[64];
        UINT scan = kbd_naive_scan_code(arrows[i]);
        assert(GetKeyNameTextW((scan & 255) << 16 | 1 << 24,
            arrow_name, lengthof(arrow_name)) > 0);
        scan = kbd_naive_scan_code(numbers[i]);
        assert(GetKeyNameTextW((scan & 255) << 16,
            number_name, lengthof(number_name)) > 0);
        assert(wcscmp(arrow_name, number_name) != 0);
        assert(controls[arrows[i]].usage != controls[numbers[i]].usage);
        test_keys[numbers[i]] = (SHORT) 0x8000;
        assert(test_read(stub, numbers[i]) == 1);
        assert(test_read(stub, arrows[i]) == 0);
        test_keys[numbers[i]] = 0;
    }
    assert(controls[VK_NUMPAD9].usage == 0x00070061);
    assert(controls[VK_ADD].usage == 0x00070057);
    assert(controls[VK_DECIMAL].usage == 0x00070063);
    assert(controls[VK_RETURN].usage == 0x00070028);
    assert(controls[KBD_NAIVE_KEYPAD_ENTER].usage == 0x00070058);
    assert(controls[VK_LSHIFT].usage == 0x000700E1);
    assert(controls[VK_RSHIFT].usage == 0x000700E5);
    assert(controls[VK_LCONTROL].usage == 0x000700E0);
    assert(controls[VK_RCONTROL].usage == 0x000700E4);
    assert(controls[VK_LMENU].usage == 0x000700E2);
    assert(controls[VK_RMENU].usage == 0x000700E6);

    test_keys[VK_F2] = 1;
    assert(test_read(stub, VK_F2) == 0);
    test_keys[VK_F2] = (SHORT) 0x8000;
    assert(test_read(stub, VK_F2) == 1);
    assert(test_read(stub, VK_F2) == 1);
    test_foreground_pid++;
    assert(test_read(stub, VK_F2) == 1);
    test_foreground = NULL;
    assert(test_read(stub, VK_F2) == 1);
    test_keys[VK_F2] = 0;
    assert(test_read(stub, VK_F2) == 0);
    assert(test_focus_queries == 0);
    test_reset();
    test_keys[VK_RETURN] = (SHORT) 0x8000;
    assert(test_read(stub, VK_RETURN) == 1);
    assert(test_read(stub, KBD_NAIVE_KEYPAD_ENTER) == 1);
    test_keys[VK_RCONTROL] = (SHORT) 0x8000;
    assert(test_read(stub, VK_LCONTROL) == 0);
    assert(test_read(stub, VK_RCONTROL) == 1);
    hid_mgr_fini();
    puts(
        "PASS: keyboard metadata, keypad, high bit, background, modifiers, "
        "Enter");
}

static void test_capture(void)
{
    struct snap before;
    struct snap after;
    struct mapped_action ma;
    struct hid *physical;
    struct hid_stub *stub;

    test_reset();
    test_foreground_pid++;
    hid_mgr_init();
    kbd_naive_create(&physical);
    stub = hid_mgr_get_named_stub("test:physical-keyboard");
    hid_stub_attach(stub, physical);
    snap_init(&before);
    test_keys[VK_LBUTTON] = (SHORT) 0x8000;
    test_keys[VK_SHIFT] = (SHORT) 0x8000;
    test_keys[VK_RSHIFT] = (SHORT) 0x8000;
    snap_init(&after);
    assert(snap_find_edge(&after, &before, &ma, true));
    assert(strcmp(hid_stub_get_dev_node(ma.hid), KBD_NAIVE_DEV_NODE) == 0);
    assert(ma.control_no == VK_RSHIFT);
    assert(ma.value_min == 1 && ma.value_max == 1);
    assert(snap_find_edge(&after, &before, &ma, false));
    assert(ma.hid == stub);
    assert(!snap_find_edge(&after, &after, &ma, true));
    snap_fini(&before);
    snap_fini(&after);

    memset(test_keys, 0, sizeof(test_keys));
    snap_init(&before);
    test_keys[VK_ESCAPE] = (SHORT) 0x8000;
    test_keys[VK_LBUTTON] = (SHORT) 0x8000;
    test_keys[VK_NUMLOCK] = (SHORT) 0x8000;
    snap_init(&after);
    assert(!snap_find_edge(&after, &before, &ma, true));
    snap_fini(&before);
    snap_fini(&after);
    assert(test_focus_queries == 0);
    hid_mgr_fini();
    puts(
        "PASS: background capture, held keys, modifiers, mouse/Escape/NumLock");
}

static void test_persistence(void)
{
    struct mapper *mapper;
    struct mapped_action ma;
    FILE *file;

    test_reset();
    hid_mgr_init();
    mapper = mapper_impl_create();
    ma.hid = hid_mgr_get_named_stub(KBD_NAIVE_DEV_NODE);
    ma.control_no = VK_F2;
    ma.value_min = 1;
    ma.value_max = 1;
    mapper_impl_set_action_map(mapper, 0, 0, 3, &ma);
    file = tmpfile();
    assert(file != NULL);
    mapper_impl_config_save(mapper, file);
    assert(!ferror(file));
    mapper_impl_destroy(mapper);
    hid_mgr_fini();

    /* Recreate devices like a fresh process before loading the saved file. */
    hid_mgr_init();
    rewind(file);
    mapper = mapper_impl_config_load(file);
    assert(mapper != NULL);
    fclose(file);
    assert(mapper_impl_get_action_map(mapper, 0, 0, &ma));
    assert(ma.hid == hid_mgr_get_named_stub(KBD_NAIVE_DEV_NODE));
    assert(ma.control_no == VK_F2);
    assert(mapper_impl_update(mapper) == 0);
    test_keys[VK_F2] = (SHORT) 0x8000;
    assert(mapper_impl_update(mapper) == (1ULL << 3));
    test_foreground_pid++;
    assert(mapper_impl_update(mapper) == (1ULL << 3));
    test_keys[VK_F2] = 0;
    assert(mapper_impl_update(mapper) == 0);
    test_keys[VK_F2] = (SHORT) 0x8000;
    assert(mapper_impl_update(mapper) == (1ULL << 3));
    test_foreground = NULL;
    assert(mapper_impl_update(mapper) == (1ULL << 3));
    test_keys[VK_F2] = 0;
    assert(mapper_impl_update(mapper) == 0);
    assert(test_focus_queries == 0);
    test_reset();
    assert(mapper_impl_update(mapper) == 0);
    mapper_impl_destroy(mapper);
    hid_mgr_fini();
    puts(
        "PASS: saved mapping reload, foreground/background mapper "
        "press/release");
}

#include "raw-input-test.h"

int main(void)
{
    test_raw_input();
    test_report_buttons();
    test_keyboard();
    test_capture();
    test_persistence();
    puts("All Naive keyboard tests passed.");

    return 0;
}
