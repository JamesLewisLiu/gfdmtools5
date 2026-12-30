/* Real completion port, synthetic interfaces. No physical device is opened. */
#undef NDEBUG
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "geninput/guid.c"
#include "geninput/hid-mgr.c"
#include "geninput/hid-transfer.h"
#include "util/log.h"

static HANDLE opening, release_open, fence;
static OVERLAPPED marker, failed, packet;
static uintptr_t active_key;
static bool stall_open, fail_submit, fail_post, unchanged;
static unsigned int opens, closes, reports, warnings;
static char warning[256];
static __thread unsigned int lock_depth;
static const char path[] = "fake#VID_1234&PID_ABCD#TEST_SERIAL";

static void enter(void)
{
    hid_mgr_lock();
    lock_depth++;
    SetLastError(ERROR_ACCESS_DENIED); /* Must not clobber the IO error. */
}

static void leave(void)
{
    lock_depth--;
    hid_mgr_unlock();
}

static BOOL WINAPI test_post(HANDLE port, DWORD n, ULONG_PTR key, OVERLAPPED *op)
{
    if (fail_post) {
        fail_post = false;
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    return PostQueuedCompletionStatus(port, n, key, op);
}

static BOOL WINAPI test_wait(HANDLE port, DWORD *n, ULONG_PTR *key,
                             OVERLAPPED **op, DWORD timeout)
{
    for (;;) {
        BOOL ok = GetQueuedCompletionStatus(port, n, key, op, timeout);
        if (ok && *op == &marker) {
            assert(SetEvent(fence));
            continue;
        }
        if (ok && *op == &failed) {
            SetLastError(ERROR_DEVICE_NOT_CONNECTED);
            return FALSE;
        }
        return ok;
    }
}

#define GetQueuedCompletionStatus test_wait
#define PostQueuedCompletionStatus test_post
#define hid_mgr_lock enter
#define hid_mgr_unlock leave
#include "geninput/io-thread.c"
#undef hid_mgr_unlock
#undef hid_mgr_lock
#undef PostQueuedCompletionStatus
#undef GetQueuedCompletionStatus

static void discard(const char *module, const char *fmt, ...)
{
}

static void record_warning(const char *module, const char *fmt, ...)
{
    assert(lock_depth == 0);
    va_list args;
    va_start(args, fmt);
    vsnprintf(warning, sizeof(warning), fmt, args);
    va_end(args);
    warnings++;
}

static void raw_close(struct hid *hid)
{
}

static const struct hid_vtbl raw_ops = {.close = raw_close};
static struct hid raw = {&raw_ops};

void kbd_naive_create(struct hid **out)
{
    *out = &raw;
}

void dev_list_init(struct dev_list *devs, const GUID *guid)
{
}

bool dev_list_next(struct dev_list *devs)
{
    return false;
}

const char *dev_list_get_dev_node(struct dev_list *devs)
{
    return NULL;
}

void dev_list_fini(struct dev_list *devs)
{
}

static void usb_close(struct hid *hid)
{
    assert(lock_depth == 0);
    closes++;
}

static bool usb_usage(const struct hid *hid, uint32_t *usage)
{
    *usage = 0x00010005;
    return true;
}

static bool usb_report(struct hid_fd *fd, OVERLAPPED *ovl, size_t bytes)
{
    assert(lock_depth && ovl == &packet && bytes == 1);
    if (fail_submit) {
        SetLastError(ERROR_DEVICE_NOT_CONNECTED);
        return false;
    }
    fd->input_changed = !unchanged;
    reports++;
    return true;
}

static const struct hid_fd_vtbl usb_ops = {
    .super = {.close = usb_close, .get_device_usage = usb_usage},
    .handle_completion = usb_report};

/* Reuse the same object and OVERLAPPED on every connection. */
static struct hid_fd usb = {.vptr = &usb_ops, .vid = 0x1234, .pid = 0xabcd};

bool pac_open(struct hid_fd **out, const char *name, HANDLE port, uintptr_t key)
{
    assert(!lock_depth);
    return false;
}

bool hid_generic_open(
    struct hid_fd **out, const char *name, HANDLE port, uintptr_t key)
{
    assert(!lock_depth && key && port == io_thread_cp);
    if (stall_open) {
        assert(SetEvent(opening));
        assert(WaitForSingleObject(release_open, 5000) == WAIT_OBJECT_0);
    }
    assert(!strcmp(name, path));
    *out = &usb;
    active_key = key;
    opens++;
    return true;
}

/* A fence is consumed only after preceding handlers have returned. */
static void sync_worker(void)
{
    assert(PostQueuedCompletionStatus(io_thread_cp, 0, 0, &marker));
    assert(WaitForSingleObject(fence, 5000) == WAIT_OBJECT_0);
}

static void send_packet(uintptr_t key, OVERLAPPED *ovl)
{
    assert(PostQueuedCompletionStatus(io_thread_cp, 1, key, ovl));
    sync_worker();
}

static void check_hotplug(void)
{
    char transient[sizeof(path)];
    strcpy(transient, path);
    hid_mgr_init();
    io_thread_init();
    assert(io_thread_cp);
    stall_open = true;
    io_thread_add_device(transient);
    /* The caller has returned, yet the driver cannot finish opening. */
    assert(WaitForSingleObject(opening, 5000) == WAIT_OBJECT_0);
    memset(transient, 0, sizeof(transient));
    assert(TryEnterCriticalSection(&hid_mgr_cs));
    struct hid_stub *stub = hid_mgr_get_named_stub(path);
    hid_stub_attach(stub, &raw);
    LeaveCriticalSection(&hid_mgr_cs);
    assert(SetEvent(release_open));
    sync_worker();
    stall_open = false;
    assert(opens == 1 && closes == 1);
    send_packet(active_key, &failed);
    assert(!warnings && hid_stub_owns(stub, &raw));
    hid_stub_detach(stub);

    io_thread_add_device(path);
    sync_worker();
    uintptr_t old = active_key;
    struct hid_watch *watch = malloc(sizeof(*watch));
    assert(watch);
    *watch = (struct hid_watch) {stub, 0};
    hid_mgr_lock();
    HANDLE wake = hid_mgr_subscribe(watch, 1);
    hid_mgr_unlock();
    assert(wake && WaitForSingleObject(wake, 0) == WAIT_TIMEOUT);
    send_packet(old, &packet);
    assert(reports == 1 && WaitForSingleObject(wake, 0) == WAIT_OBJECT_0);
    /* Two duplicate arrivals can only trigger one recheck. */
    io_thread_add_device(path);
    io_thread_add_device(path);
    send_packet(old, &failed);
    assert(warnings == 1 && opens == 3 && closes == 2 && active_key != old);
    assert(strstr(warning, "0000048f") && strstr(warning, "gamepad") &&
           strstr(warning, "VID_1234 PID_ABCD") && !strstr(warning, "SERIAL"));
    assert(WaitForSingleObject(wake, 0) == WAIT_OBJECT_0); /* removed */
    send_packet(old, &failed);
    send_packet(old, &packet);
    assert(WaitForSingleObject(wake, 0) == WAIT_TIMEOUT);
    assert(warnings == 1 && reports == 1 && hid_stub_is_attached(stub));
    send_packet(active_key, &packet);
    assert(reports == 2);
    assert(WaitForSingleObject(wake, 0) == WAIT_OBJECT_0); /* reconnected */
    unchanged = true; /* Output-only or a duplicate IN report */
    send_packet(active_key, &packet);
    assert(reports == 3 && WaitForSingleObject(wake, 0) == WAIT_TIMEOUT);
    unchanged = false;
    assert(CloseHandle(wake));
    fail_submit = true;
    send_packet(active_key, &packet);
    fail_submit = false;
    assert(warnings == 2 && opens == 3 && closes == 3);
    assert(!hid_stub_is_attached(stub));

    fail_post = true;
    io_thread_add_device(path);
    sync_worker();
    assert(warnings == 3 && opens == 3);
    io_thread_add_device(path);
    io_thread_fini(); /* Successful STOP follows the preceding ADD. */
    assert(opens == 4 && !io_thread_cp);
    hid_mgr_fini();
    assert(closes == 4);

    hid_mgr_init();
    io_thread_init();
    fail_post = true;
    io_thread_fini(); /* Failed STOP must wake the blocked consumer. */
    assert(warnings == 4 && !io_thread_cp);
    hid_mgr_fini();
}

static void check_cancel(void)
{
    char name[96], buf[4];
    snprintf(name, sizeof(name), "\\\\.\\pipe\\gfdm-io-test-%lu", GetCurrentProcessId());
    HANDLE port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
    assert(port);
    HANDLE fd = CreateNamedPipeA(name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 64, 64, 0, NULL);
    assert(fd != INVALID_HANDLE_VALUE);
    HANDLE client = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                                OPEN_EXISTING, 0, NULL);
    assert(client != INVALID_HANDLE_VALUE);
    assert(CreateIoCompletionPort(fd, port, 1, 0) == port);

    struct hid_transfer input = {0}, output = {0};
    DWORD n;
    ULONG_PTR key;
    OVERLAPPED *ovl;
    for (int i = 0; i < 2; i++) {
        assert(hid_transfer_start(&input, fd, buf, sizeof(buf), false));
        assert(WriteFile(client, "TAP!", 4, &n, NULL) && n == 4);
        assert(GetQueuedCompletionStatus(port, &n, &key, &ovl, 5000));
        assert(n == 4 && key == 1 && ovl == &input.ovl && !memcmp(buf, "TAP!", 4));
    }

    /* The peer supplies no more data and does not read our write. */
    static char large[128 * 1024];
    assert(hid_transfer_start(&input, fd, buf, sizeof(buf), false));
    assert(hid_transfer_start(&output, fd, large, sizeof(large), true));
    assert(input.ovl.hEvent && output.ovl.hEvent &&
           input.ovl.hEvent != output.ovl.hEvent);
    hid_transfer_fini(&input, fd);
    hid_transfer_fini(&output, fd);
    assert(HasOverlappedIoCompleted(&input.ovl));
    assert(HasOverlappedIoCompleted(&output.ovl));
    unsigned int seen = 0;
    for (int i = 0; i < 2; i++) {
        BOOL ok = GetQueuedCompletionStatus(port, &n, &key, &ovl, 5000);
        /* A write can complete before cancellation on a larger pipe buffer. */
        assert((!ok && GetLastError() == ERROR_OPERATION_ABORTED) ||
               (ok && ovl == &output.ovl));
        seen |= ovl == &input.ovl ? 1u : ovl == &output.ovl ? 2u : 0u;
    }
    assert(seen == 3);
    CloseHandle(client);
    CloseHandle(fd);
    CloseHandle(port);
}

int main(void)
{
    log_to_external(discard, discard, record_warning, discard);
    opening = CreateEvent(NULL, FALSE, FALSE, NULL);
    release_open = CreateEvent(NULL, FALSE, FALSE, NULL);
    fence = CreateEvent(NULL, FALSE, FALSE, NULL);
    assert(opening && release_open && fence);
    check_hotplug();
    check_cancel();
    CloseHandle(opening);
    CloseHandle(release_open);
    CloseHandle(fence);
    puts("PASS: asynchronous HID arrival, disconnect, reconnect, stale IOCP "
         "packets, ownership, STOP and overlapped cancellation");
    return 0;
}
