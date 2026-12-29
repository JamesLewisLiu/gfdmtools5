#include <stdlib.h>

#include <windows.h>

#include "geninput/hid-mgr.h"
#include "geninput/kbd-naive.h"

#include "util/log.h"
#include "util/mem.h"
#include "util/str.h"

struct hid_stub {
    struct hid_stub *next;
    char *dev_node;
    struct hid *hid;
    uintptr_t io_key;
    bool io_recheck;
};

static CRITICAL_SECTION hid_mgr_cs;
static struct hid_stub *hid_stubs;

static bool hid_stub_check(struct hid_stub *stub, bool ok);

void hid_mgr_init(void)
{
    struct hid *hid;

    InitializeCriticalSection(&hid_mgr_cs);
    hid_stubs = NULL;

    kbd_naive_create(&hid);
    hid_stub_attach(hid_mgr_get_named_stub(KBD_NAIVE_DEV_NODE), hid);
}

struct hid_stub *hid_mgr_get_first_stub(void)
{
    return hid_stubs;
}

struct hid_stub *hid_mgr_get_next_stub(struct hid_stub *stub)
{
    return stub->next;
}

struct hid_stub *hid_mgr_get_named_stub(const char *dev_node)
{
    struct hid_stub *pos;

    for (pos = hid_stubs; pos != NULL; pos = pos->next) {
        if (_stricmp(pos->dev_node, dev_node) == 0) {
            return pos;
        }
    }

    pos = xmalloc(sizeof(*pos));

    pos->next = hid_stubs;
    pos->dev_node = str_dup(dev_node);
    pos->hid = NULL;
    pos->io_key = 0;
    pos->io_recheck = false;

    hid_stubs = pos;

    return pos;
}

void hid_mgr_lock(void)
{
    EnterCriticalSection(&hid_mgr_cs);
}

void hid_mgr_unlock(void)
{
    LeaveCriticalSection(&hid_mgr_cs);
}

void hid_mgr_fini(void)
{
    struct hid_stub *next;
    struct hid_stub *pos;

    for (pos = hid_stubs; pos != NULL; pos = next) {
        next = pos->next;

        if (pos->hid != NULL) {
            hid_close(pos->hid);
        }

        free(pos->dev_node);
        free(pos);
    }

    DeleteCriticalSection(&hid_mgr_cs);
}

static bool hid_stub_check(struct hid_stub *stub, bool ok)
{
    if (!ok) {
        log_warning("Detaching unresponsive input device");
        hid_stub_detach(stub);
    }

    return ok;
}

void hid_stub_attach(struct hid_stub *stub, struct hid *hid)
{
    if (stub->hid != NULL) {
        hid_close(stub->hid);
    }

    stub->hid = hid;
    stub->io_key = 0;
    stub->io_recheck = false;
}

void hid_stub_detach(struct hid_stub *stub)
{
    if (stub->hid != NULL) {
        hid_close(stub->hid);
    }

    stub->hid = NULL;
    stub->io_key = 0;
    stub->io_recheck = false;
}

bool hid_stub_owns(const struct hid_stub *stub, const struct hid *hid)
{
    return stub->hid == hid;
}

bool hid_stub_is_attached(struct hid_stub *stub)
{
    return stub->hid != NULL;
}

bool hid_stub_get_device_usage(struct hid_stub *stub, uint32_t *usage)
{
    if (stub->hid == NULL) {
        return false;
    }

    return hid_stub_check(stub, hid_get_device_usage(stub->hid, usage));
}

bool hid_stub_get_controls(
    struct hid_stub *stub, struct hid_control *controls, size_t *ncontrols)
{
    if (stub->hid == NULL) {
        return false;
    }

    return hid_stub_check(
        stub, hid_get_controls(stub->hid, controls, ncontrols));
}

bool hid_stub_get_lights(
    struct hid_stub *stub, struct hid_light *lights, size_t *nlights)
{
    if (stub->hid == NULL) {
        return false;
    }

    return hid_stub_check(stub, hid_get_lights(stub->hid, lights, nlights));
}

const char *hid_stub_get_dev_node(struct hid_stub *stub)
{
    return stub->dev_node;
}

bool hid_stub_get_name(struct hid_stub *stub, wchar_t *chars, size_t *nchars)
{
    if (stub->hid == NULL) {
        return false;
    }

    return hid_stub_check(stub, hid_get_name(stub->hid, chars, nchars));
}

bool hid_stub_get_value(
    struct hid_stub *stub, size_t control_no, int32_t *out_value)
{
    if (stub->hid == NULL) {
        return false;
    }

    return hid_stub_check(
        stub, hid_get_value(stub->hid, control_no, out_value));
}

bool hid_stub_set_light(
    struct hid_stub *stub, size_t light_no, uint32_t intensity)
{
    if (stub->hid == NULL) {
        return false;
    }

    return hid_stub_check(stub, hid_set_light(stub->hid, light_no, intensity));
}

bool hid_stub_begin_io(struct hid_stub *stub)
{
    /* An arrival can beat the last completion of the preceding connection.
       Remember just one retry, and only for a USB-owned path. */
    if (stub->io_key) {
        stub->io_recheck = true;
    }
    return !stub->hid;
}

bool hid_stub_attach_io(struct hid_stub *stub, struct hid_fd *fd, uintptr_t key)
{
    if (stub->hid || !key) {
        return false;
    }

    stub->hid = (struct hid *) fd;
    stub->io_key = key;
    stub->io_recheck = false;
    return true;
}

struct hid_fd *hid_mgr_io_complete(
    uintptr_t key, OVERLAPPED *ovl, size_t nbytes, DWORD *error,
    const char **recheck)
{
    /* A reconnect reuses the mapping stub and might recycle both heap
       addresses. Only a matching, live connection may touch the packet. */
    for (struct hid_stub *s = hid_stubs; s != NULL; s = s->next) {
        if (!key || s->io_key != key) {
            continue;
        }

        struct hid_fd *fd = (struct hid_fd *) s->hid;
        if (!*error) {
            if (hid_fd_handle_completion(fd, ovl, nbytes)) {
                return NULL;
            }
            *error = GetLastError();
            if (!*error) {
                *error = ERROR_INVALID_DATA;
            }
        }
        if (s->io_recheck) {
            *recheck = s->dev_node;
        }
        s->io_key = 0;
        s->io_recheck = false;
        s->hid = NULL;
        return fd;
    }

    return NULL;
}
