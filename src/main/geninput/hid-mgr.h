#ifndef GENINPUT_HID_MGR_H
#define GENINPUT_HID_MGR_H

#include <windows.h>

#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

#include "geninput/hid.h"

/* A subscription contains only stable stub references and control indices.
   Event producers must not traverse a mapper or sample input themselves. */
struct hid_watch {
    struct hid_stub *stub;
    size_t control;
};

/* Takes ownership of bindings, even on failure. */
HANDLE hid_mgr_subscribe(struct hid_watch *bindings, size_t count);
void hid_notify_control(struct hid_stub *stub, size_t control);
void hid_notify_key(UINT key);

void hid_mgr_init(void);
void hid_mgr_lock(void);
void hid_mgr_unlock(void);
struct hid_stub *hid_mgr_get_first_stub(void);
struct hid_stub *hid_mgr_get_next_stub(struct hid_stub *stub);
struct hid_stub *hid_mgr_get_named_stub(const char *dev_node);
void hid_mgr_fini(void);

const char *hid_stub_get_dev_node(struct hid_stub *stub);
void hid_stub_attach(struct hid_stub *stub, struct hid *hid);
void hid_stub_detach(struct hid_stub *stub);
bool hid_stub_get_name(struct hid_stub *stub, wchar_t *name, size_t *nchars);
/* Internal identity check. Call while holding the HID manager lock. */
bool hid_stub_owns(const struct hid_stub *stub, const struct hid *hid);
bool hid_stub_is_attached(struct hid_stub *stub);
/* Query metadata under hid_mgr_lock without binding, polling or detaching. */
bool hid_stub_control_absolute(const struct hid_stub *stub, size_t index);
bool hid_stub_get_device_usage(struct hid_stub *stub, uint32_t *usage);
bool hid_stub_get_controls(
    struct hid_stub *stub, struct hid_control *controls, size_t *ncontrols);
bool hid_stub_get_lights(
    struct hid_stub *stub, struct hid_light *lights, size_t *nlights);
bool hid_stub_get_value(
    struct hid_stub *stub, size_t control_no, int32_t *out_value);
bool hid_stub_set_light(
    struct hid_stub *stub, size_t light_no, uint32_t intensity);
/* Private to the USB worker. These calls require the manager lock.
   On failure the worker owns the retired device and closes it unlocked. */
bool hid_stub_begin_io(struct hid_stub *stub);
bool hid_stub_attach_io(struct hid_stub *stub, struct hid_fd *fd, uintptr_t key);
struct hid_fd *hid_mgr_io_complete(
    uintptr_t key, OVERLAPPED *ovl, size_t nbytes, DWORD *error,
    const char **recheck);

#endif
