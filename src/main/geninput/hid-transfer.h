#ifndef GENINPUT_HID_TRANSFER_H
#define GENINPUT_HID_TRANSFER_H

#include <windows.h>
#include <stdbool.h>

/* IN and OUT can be outstanding on the same handle. Give each its own
   event so teardown can drain the exact request after cancellation.
   IOCP notifications remain enabled (the event handle low bit is clear). */
struct hid_transfer {
    OVERLAPPED ovl;
    bool submitted;
};

static inline bool hid_transfer_start(
    struct hid_transfer *x, HANDLE file, void *data, DWORD bytes, bool output)
{
    HANDLE event = x->ovl.hEvent;
    if (!event) {
        event = CreateEvent(NULL, TRUE, FALSE, NULL);
        if (!event) {
            return false;
        }
    }
    x->ovl = (OVERLAPPED) {.hEvent = event};
    BOOL ok = output ? WriteFile(file, data, bytes, NULL, &x->ovl) :
                       ReadFile(file, data, bytes, NULL, &x->ovl);
    x->submitted = ok || GetLastError() == ERROR_IO_PENDING;
    return x->submitted;
}

static inline void hid_transfer_fini(struct hid_transfer *x, HANDLE file)
{
    if (x->submitted && !HasOverlappedIoCompleted(&x->ovl)) {
        DWORD ignored;
        CancelIoEx(file, &x->ovl);
        /* Cancellation is asynchronous. Even if it races completion,
           the buffer and OVERLAPPED must survive until the driver finishes. */
        GetOverlappedResult(file, &x->ovl, &ignored, TRUE);
    }
    if (x->ovl.hEvent) {
        CloseHandle(x->ovl.hEvent);
    }
}

#endif
