#include <string.h>

#include "cconfig/cconfig-util.h"
#include "gfdmhook1/config.h"
#include "gfdmhook1/display-mode.h"
#include "security/id.h"
#include "util/log.h"

#define SERVER_KEY "eamuse.server"
#define PCBID_KEY "eamuse.pcbid"
#define EAMID_KEY "eamuse.eamid"
#define MCODE_KEY "security.mcode"
#define DM_SUBFRAME_KEY "timing.dm_subframe"
#define JAMMA_EVENTS_KEY "timing.jamma_events"
#define TIMING_STATS_KEY "timing.stats"
#define KEYBOARD_KEY "input.keyboard"
#define MODS_KEY "mods.enabled"
#define CARDIO_KEY "cardio.enabled"
#define LAYERED_KEY "layered.enabled"
#define LAYERED_FULL_VERIFY_KEY "layered.full_verify"
#define FULLSCREEN_KEY "gfx.fullscreen"
#define FRAME_RATE_LIMIT_KEY "gfx.frame_rate_limit"
#define FORCED_REFRESH_RATE_KEY "gfx.forced_refresh_rate"

static const struct net_addr default_server = {
    .type = NET_ADDR_TYPE_HOSTNAME,
    .hostname = {.host = NET_LOCALHOST_NAME, .port = 80},
};

static void gfdm_config_get_id(struct cconfig *config, const char *key,
                               struct security_id *out)
{
    const struct cconfig_entry *entry = cconfig_get(config, key);
    struct security_id id;

    if (entry != NULL) {
        if (strlen(entry->value) == sizeof(id) * 2 &&
            security_id_parse(entry->value, &id)) {
            *out = id;
            return;
        }
        log_warning("Invalid %s: expected exactly 20 hexadecimal digits", key);
    }
    *out = security_id_default;
}

void gfdmhook1_config_init(struct cconfig *config, const char *default_mcode)
{
    cconfig_util_set_str(
        config,
        SERVER_KEY,
        "localhost:80",
        "e-amusement server URL or host:port");
    hooklib_config_adapter_init(config);
#if GFDM_MOD
    cconfig_util_set_bool(config, MODS_KEY, GFDM_MOD != 0,
        "enable EXE-local data_mods files, PNG texture packing and XML merging");
#endif
    cconfig_util_set_bool(config, CARDIO_KEY, false,
        "enable CardIO HID readers (disabled by default)");
    cconfig_util_set_bool(config, LAYERED_KEY, false,
        "V4-V8: require verified unpacked objects and forbid packed fallback");
    cconfig_util_set_bool(config, LAYERED_FULL_VERIFY_KEY, false,
        "Rehash all current-version objects instead of reusing unchanged NTFS verification");
    cconfig_util_set_data(
        config,
        PCBID_KEY,
        (const uint8_t *) &security_id_default,
        sizeof(security_id_default),
        "system/network PCBID and black roundplug ID");
    cconfig_util_set_data(
        config,
        EAMID_KEY,
        (const uint8_t *) &security_id_default,
        sizeof(security_id_default),
        "white roundplug EAMID");
    cconfig_util_set_str(
        config,
        MCODE_KEY,
        default_mcode,
        "security mcode (8 characters; default follows version and GF/DM mode)");
    cconfig_util_set_bool(
        config,
        KEYBOARD_KEY,
        false,
        "enable the default keyboard-to-panel mapping");
    cconfig_util_set_bool(config, DM_SUBFRAME_KEY, true,
        "use per-pad acquisition times for manual DrumMania judgement");
    cconfig_util_set_bool(config, JAMMA_EVENTS_KEY, true,
        "wake the JAMMA reader on input and coalesce idle replies");
    cconfig_util_set_bool(config, TIMING_STATS_KEY, false,
        "periodically report presentation intervals and input sampling");
    cconfig_util_set_int(
        config,
        FULLSCREEN_KEY,
        1,
        "display mode: 0 window, 1 fullscreen 4:3 (default), "
        "2 fullscreen stretch (restart required)");
    cconfig_util_set_float(
        config,
        FRAME_RATE_LIMIT_KEY,
        60.0,
        "software frame-rate limit in Hz (0 disables the limiter)");
    cconfig_util_set_int(
        config,
        FORCED_REFRESH_RATE_KEY,
        60,
        "fullscreen refresh rate in Hz (0 disables the override)");
}

void gfdmhook1_config_get(
    struct gfdmhook1_config *out, struct cconfig *config,
    const char *default_mcode)
{
    char server[1024];
    char mcode[sizeof(struct security_mcode) + 1];
    char display_mode[32];

    memset(out, 0, sizeof(*out));
    out->server = default_server;
    memset(&out->adapter, 0, sizeof(out->adapter));
    out->keyboard = false;
    out->frame_rate_limit = 60.0f;
    out->forced_refresh_rate = 60;

    if (cconfig_util_get_str(config, SERVER_KEY, server, sizeof(server), "localhost:80")) {
        if (!net_str_parse(server, &out->server)) {
            log_warning("Invalid %s, using localhost:80", SERVER_KEY);
            out->server = default_server;
        }
    }

    hooklib_config_adapter_get(&out->adapter, config);

    gfdm_config_get_id(config, PCBID_KEY, &out->pcbid);
    gfdm_config_get_id(config, EAMID_KEY, &out->eamid);

    if (!cconfig_util_get_str(
            config, MCODE_KEY, mcode, sizeof(mcode), default_mcode) ||
        !security_mcode_parse(mcode, &out->mcode)) {
        log_warning("Invalid %s, using %s", MCODE_KEY, default_mcode);
        security_mcode_parse(default_mcode, &out->mcode);
    }

    cconfig_util_get_bool(config, DM_SUBFRAME_KEY, &out->dm_subframe, true);
    cconfig_util_get_bool(config, JAMMA_EVENTS_KEY, &out->jamma_events, true);
    cconfig_util_get_bool(config, TIMING_STATS_KEY, &out->timing_stats, false);
    cconfig_util_get_bool(config, KEYBOARD_KEY, &out->keyboard, false);
#if GFDM_MOD
    cconfig_util_get_bool(config, MODS_KEY, &out->mods, true);
#endif
    cconfig_util_get_bool(config, CARDIO_KEY, &out->cardio, false);
    cconfig_util_get_bool(config, LAYERED_KEY, &out->layered, false);
    cconfig_util_get_bool(config, LAYERED_FULL_VERIFY_KEY, &out->layered_full_verify, false);
    if (!cconfig_util_get_str(config, FULLSCREEN_KEY, display_mode,
            sizeof(display_mode) - 1, "1") ||
        !gfdm_display_parse_mode(display_mode, &out->display_mode)) {
        log_warning("Invalid %s, using fullscreen 4:3 (1)", FULLSCREEN_KEY);
        out->display_mode = GFDM_DISPLAY_FULLSCREEN_FIT;
    }
    if (!cconfig_util_get_float(
            config, FRAME_RATE_LIMIT_KEY, &out->frame_rate_limit, 60.0)) {
        log_warning("Invalid %s, using 60 Hz", FRAME_RATE_LIMIT_KEY);
        out->frame_rate_limit = 60.0f;
    }
    /* The five tick bins below the DM manual call site assume 60 Hz. */
    if (!(out->frame_rate_limit >= 59.9f && out->frame_rate_limit <= 60.1f))
        out->dm_subframe = false;
    if (!cconfig_util_get_int(
            config, FORCED_REFRESH_RATE_KEY, &out->forced_refresh_rate, 60)) {
        log_warning("Invalid %s, using 60 Hz", FORCED_REFRESH_RATE_KEY);
        out->forced_refresh_rate = 60;
    }
}
