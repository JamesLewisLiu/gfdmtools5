#ifndef GFDMHOOK1_MOD_CODEC_H
#define GFDMHOOK1_MOD_CODEC_H
#include <stddef.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
struct gfdm_mod_backend {
    void *context;
    int (*read_base)(void *, unsigned char **, size_t *);
    int (*xml_text)(const unsigned char *, size_t, unsigned char **, size_t *);
    void (*release)(void *);
    void (*log)(int, const char *);
};
enum gfdm_mod_result { GFDM_MOD_NONE, GFDM_MOD_FILE, GFDM_MOD_GENERATED };
/* Return an absolute path below root for either kind of override. */
enum gfdm_mod_result gfdm_mod_resolve(const char *root, const char *relative,
    const struct gfdm_mod_backend *backend, char *output, size_t capacity);
#ifdef __cplusplus
}
#endif
#endif
