#include <windows.h>

#include <stdlib.h>

#include "geninput/dev-list.h"
#include "geninput/hid-generic.h"
#include "geninput/hid-mgr.h"
#include "geninput/hid.h"
#include "geninput/io-thread.h"
#include "geninput/pacdrive.h"

#include "util/defs.h"
#include "util/log.h"
#include "util/mem.h"
#include "util/thread.h"

static HANDLE io_thread_cp;
static int io_thread_id;

static void io_thread_proc_add_device(const char *dev_node);
static void io_thread_proc_init(void);
static void io_thread_proc_main_loop(void);
static void io_thread_proc_fini(void);
static int io_thread_proc(void *param);

static void io_thread_proc_add_device(const char *dev_node)
{
    static uintptr_t generation;
    struct hid_stub *stub;
    struct hid_fd *fd;

    hid_mgr_lock();
    stub = hid_mgr_get_named_stub(dev_node);
    bool available = hid_stub_begin_io(stub);
    hid_mgr_unlock();
    if (!available) {
        return;
    }

    /* Stubs live until after the IO thread joins. This is the only IOCP
       consumer, so no completion can be dispatched before publication.
       The key identifies one open, not the reusable stub or OVERLAPPED. */
    if (++generation == 0) {
        ++generation;
    }
    if (!pac_open(&fd, dev_node, io_thread_cp, generation) &&
        !hid_generic_open(&fd, dev_node, io_thread_cp, generation)) {
        return;
    }

    hid_mgr_lock();
    bool published = hid_stub_attach_io(stub, fd, generation);
    hid_mgr_unlock();
    if (!published) {
        /* A Raw device or another backend claimed the path during open. */
        hid_close(((struct hid *) fd));
    }
}

static const char *io_thread_kind(uint32_t usage)
{
    switch (usage) {
        case 0x00010000: return "PacDrive";
        case 0x00010002: return "mouse";
        case 0x00010004: return "joystick";
        case 0x00010005: return "gamepad";
        case 0x00010006: return "keyboard";
        case 0x00010007: return "keypad";
        case 0x00010008: return "multi-axis";
        case 0x000c0001: return "consumer control";
        default: return "generic";
    }
}

static void io_thread_retire(struct hid_fd *fd, DWORD error)
{
    struct hid *hid = (struct hid *) fd;
    uint32_t usage = 0;
    hid_get_device_usage(hid, &usage);
    log_warning(
        "HID %s VID_%04X PID_%04X usage=%08x disconnected: %08x",
        io_thread_kind(usage), (unsigned int) fd->vid, (unsigned int) fd->pid,
        (unsigned int) usage, (unsigned int) error);
    hid_close(hid);
}

static void io_thread_proc_init(void)
{
    HANDLE cp;
    const char *dev_node;
    struct dev_list devs;

    cp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
    if (cp == NULL) {
        log_warning(
            "Creating USB completion port failed: %08x",
            (unsigned int) GetLastError());
        return;
    }
    /* The message thread may already be receiving hotplug notifications. */
    InterlockedExchangePointer(&io_thread_cp, cp);

    dev_list_init(&devs, &hid_guid);

    while (dev_list_next(&devs)) {
        dev_node = dev_list_get_dev_node(&devs);
        io_thread_proc_add_device(dev_node);
    }

    dev_list_fini(&devs);

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

    log_info(
        "USB I/O thread ready, thread id = %d",
        (unsigned int) GetCurrentThreadId());
}

static void io_thread_proc_main_loop(void)
{
    uintptr_t ctx;
    OVERLAPPED *p_ovl;
    DWORD nbytes;
    BOOL ok;
    DWORD error;

    for (;;) {
        /* Device reports, hotplug commands and STOP all wake this port.
           Polling it with a zero timeout and sleeping on an empty queue
           delayed the first report after every idle interval. */
        ok = GetQueuedCompletionStatus(
            io_thread_cp, &nbytes, (ULONG_PTR *) &ctx, &p_ovl, INFINITE);
        error = ok ? ERROR_SUCCESS : GetLastError();

        if (p_ovl != NULL) {
            /* Failed transfers also carry an OVERLAPPED. The manager
               unlinks the failed owner before any logging or driver close. */
            if (!ok && !error) {
                error = ERROR_GEN_FAILURE;
            }
            const char *recheck = NULL;
            hid_mgr_lock();
            struct hid_fd *retired = hid_mgr_io_complete(
                ctx, p_ovl, ok ? nbytes : 0, &error, &recheck);
            hid_mgr_unlock();
            if (retired != NULL) {
                io_thread_retire(retired, error);
                if (recheck) {
                    io_thread_proc_add_device(recheck);
                }
            }
        } else if (ok) {
            /* With no OVERLAPPED the key is either a stable HID stub
               (arrival) or zero (STOP), never the caller's stack. */
            if (!ctx) {
                break;
            }
            io_thread_proc_add_device(
                hid_stub_get_dev_node((struct hid_stub *) ctx));
        } else if (error == ERROR_ABANDONED_WAIT_0 ||
                   error == ERROR_INVALID_HANDLE) {
            /* Shutdown closed the port after a failed STOP post. */
            break;
        } else {
            /* Back off only on a failed wait, never on an idle port. */
            log_warning(
                "USB completion wait failed: %08x", (unsigned int) error);
            Sleep(10);
        }
    }
}

static void io_thread_proc_fini(void)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);

    log_misc("USB I/O thread shutting down");
}

static int io_thread_proc(void *param)
{
    HANDLE barrier;

    barrier = param;

    io_thread_proc_init();
    SetEvent(barrier);

    if (io_thread_cp != NULL) {
        io_thread_proc_main_loop();
        io_thread_proc_fini();
    }

    return 0;
}

void io_thread_init(void)
{
    HANDLE barrier;

    barrier = CreateEvent(NULL, TRUE, FALSE, NULL);

    io_thread_id = thread_create(io_thread_proc, barrier, 16384, 0);

    WaitForSingleObject(barrier, INFINITE);
    CloseHandle(barrier);
}

void io_thread_add_device(const char *dev_node)
{
    HANDLE cp = InterlockedCompareExchangePointer(&io_thread_cp, NULL, NULL);
    if (cp == NULL) {
        /* The initial device scan runs after publishing the port. */
        return;
    }

    /* WM_DEVICECHANGE owns the incoming string only during the callback.
       The manager interns each path once and frees it after both workers
       have joined. Raw input may continue while USB discovery runs. */
    hid_mgr_lock();
    struct hid_stub *stub = hid_mgr_get_named_stub(dev_node);
    hid_mgr_unlock();

    if (!PostQueuedCompletionStatus(cp, 0, (uintptr_t) stub, NULL)) {
        log_warning(
            "Posting USB hotplug failed: %08x", (unsigned int) GetLastError());
    }
}

void io_thread_fini(void)
{
    bool posted = false;

    if (io_thread_cp != NULL) {
        /* The message thread has joined. FIFO therefore processes all
           previous arrivals before STOP; abandoned keys own no resources. */
        posted = PostQueuedCompletionStatus(io_thread_cp, 0, 0, NULL);
        if (!posted) {
            /* Wake a blocked worker even if the STOP packet could not be
               queued. The message thread has already joined at this point. */
            log_warning(
                "Posting USB stop failed: %08x", (unsigned int) GetLastError());
            CloseHandle(io_thread_cp);
        }
    }

    thread_join(io_thread_id, NULL);
    thread_destroy(io_thread_id);
    if (posted) {
        CloseHandle(io_thread_cp);
    }
    io_thread_cp = NULL;
}
