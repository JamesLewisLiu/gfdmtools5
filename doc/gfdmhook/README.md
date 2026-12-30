# Build variants

`make` builds both independent x86 variants. `make GFDM_MOD=0 all` builds only
normal; `make GFDM_MOD=1 all` builds only MOD. Objects and outputs are isolated
under build/normal and build/mod, each containing five flat version ZIPs.
Actions publishes separate normal/MOD package and test artifacts. Both variants
retain verified shared data and full verification. The normal hook does not
link the mod codec or access data_mods; its UI has no mod controls. The MOD hook
retains complete-file overrides, PNG packing and XML merging. Install the hook
and config.exe from the same variant; existing configuration/saves can be kept.
Changing to normal does not require deleting your mod folder.

# gfdmhook1

## Dynamic file, PNG and XML mods

The GFDM configuration page has separate controls for `mods.enabled` (on by
default), `layered.enabled` (off by default) and `layered.full_verify` (off by
default). Saving with mods enabled creates EXE-local `data_mods` if missing.
Disabling mods bypasses mod discovery, mounting and conversion even if the
folder exists. Shared-data selection and verification remain independent.
Missing keys preserve the defaults, so existing installs keep working. Restart
the game after saving configuration changes; the page shows one common reminder
for all settings, including CardIO. Existing configuration comments are preserved.

Create `data_mods` beside the game EXE before starting the game. Each mod has
its own subdirectory. For the resource `/data/product/d3/model/example.bin`,
use `data_mods/my_mod/product/d3/model/example.bin`. The directory is anchored
to the EXE, independent of the working directory and of the shared data root.
GF and DM in the same version directory share this mod search root.

This overlay works with both `layered.enabled=false` (ordinary game data/PAK)
and `layered.enabled=true` (the verified shared object store). It does not turn
on shared-data routing or change its manifest. On each resource open, the first
matching mod directory in case-insensitive alphabetical order wins. `_cache`
is excluded. Adding, replacing or removing files/subdirectories is reflected
on the next open; already-open handles and resources cached by the game keep
their existing contents. Create the root before launch, or restart after adding
the root for the first time. With no root, the mod hooks stay inactive.

Only reads and read-side stat/path conversion are redirected. Missing overrides
use the original packed/loose/shared route. Save paths, shared backing objects,
pack metadata and finfolist are excluded. Base files are not rewritten. Diagnostic
per-file messages remain subject to `-Y` logging. No configuration changes or
additional proxy DLL are required.

Complete files can replace game-ready BIN/XML/chart/media resources. PNG
replacements are automatically packed into GFDM texture BINs using the texbin
codec from [ifs_layeredfs](https://github.com/mon/ifs_layeredfs), pinned at
`a0312f8a23a2a7823bdb6a0f634cb58847874c1b`. For
`/data/product/d3/model/example.bin`, put an image at
`data_mods/my_mod/product/d3/model/example/IMAGE_NAME.png` or under its `tex/`
subdirectory. Use the internal texture or atlas-rectangle name. Earlier mod
folders win per image; within one mod the flat PNG wins over `tex/`. If a whole
BIN replacement also exists, it becomes the base for PNG patches. The codec
preserves unrelated images and handles atlas rectangles. IFS/ARC member
extraction/repacking is not included; this uses the classic GFDM BIN format.

For `/data/product/example.xml`, use
`data_mods/my_mod/product/example.merged.xml`. Keep the same root element as the
base. Children are appended in mod-folder order, matching upstream merge
behavior; existing nodes are not replaced or deduplicated. A whole XML override
becomes the merge base if present. Native binary XML is decoded with that
version's AVS before merging. Text encoding and AVS type attributes must remain
appropriate for the original file.

Whole-file, PNG and XML lookup share a single directory scan per request.
The converter reads the base archive directly from the supplied memory and
uses the same PNG bytes for inspection and decoding. Use folder names that
round-trip in the active Windows code page. Unrepresentable names are skipped
to avoid selecting a different file by an approximate name.

Generated files live in EXE-local `data_mods/_cache/generated/`. Mod additions,
changes and removals invalidate the affected result on the next open; the first
conversion can take time. Unchanged results are reused, including across
launches, with source/build keys and content checksums. Already-loaded game
resources still need a reload. Invalid patches warn once per input revision and
fall back to the whole-file override or native data. Original files are never
rewritten. Old generated cache files can be removed while the game is closed.
Keep `IFS-MOD-LICENSES.txt` with redistributed binaries; the third-party codec
retains its own licenses. No additional DLL or command-line switch is required.

## Console logging

Without `-Y`, the hook prints startup summaries, important status changes,
warnings and errors. Input/JAMMA changes, effector phases, frame counters and
individual layered-object opens are diagnostic details and are suppressed.
Hook/backend miscellaneous messages are filtered before formatting, and raw
records are filtered before the output lock or debugger/console writes. Native
AVS info/debug records are suppressed; warnings, errors and unclassified records
remain visible. This also applies with `-D` unless `-Y` is present.

Use `-Y` for full diagnostic console and file output (`log.log`), or
`-Y "path/to/game.log"` to select a file. Detailed mode retains synchronous
output and can affect timing; use normal mode for gameplay. No default log file
is created. This reduces logging work but does not establish that logging caused
every frame drop or judgement variation.

While a V4-V8 GF/DM process is running, the hook holds Windows display and
system power requests so controller-only play, TEST and autoplay do not let
the idle timer turn off the monitor or put the computer to sleep. This also
applies while the game is in the background. The request is released at DLL
detach; Windows also cleans it up on process termination. No power-plan
settings or synthetic keyboard/mouse input are used. Windows 7 or later is
required for this feature; missing/failed APIs are logged without aborting
the game. Explicit Sleep, lid-close actions and administrator power policies
remain under Windows control. Successful startup logs
`GFDM power: display and system idle sleep inhibited while running`.

## DM input and Naive navigation keys

DM pads and START use native input bank 0; Menu Left/Right use bank 1.
The same compact left/right bit positions have separate meanings in those
banks. The hook keeps them separate for all V4-V8 builds, including layered
mode. Existing mapper action indices and binding files remain compatible.

The asynchronous JAMMA reader observes pad transitions between game reads.
For each of the six DM pads the hook remembers one undelivered press for up
to 50 ms. Only a bank 0 read can consume it. If a release and a new press
both occurred while the last reported level was high, the next read reports
low and the following read can report the new press. Held pads do not repeat.
Multiple strikes on a single pad within a read interval can still coalesce.
A retrigger that needs a low sample can be delivered one update later than
another pad struck at the same time. A pulse missed by every sampler cannot
be recovered. The hook does not change judgement windows, offsets, chart
timing or the audio clock. GF, menu and system buttons retain level polling.

### DM manual hit timing

With the normal 60 Hz limiter, `timing.dm_subframe=true` (default) uses the
first observed edge of each pad to reduce variation within one game update.
The original 300 Hz song clock, note windows and saved offset remain intact.
For manual candidates of an active pad only, the offset getter accounts for
how long the press waited for bank 0. The middle fifth of the frame keeps the
native value, with changes limited to two ticks in either direction (6.67 ms).
Chords retain independent timestamps. The correction does not reconstruct
hardware latency, compensate an entire missed frame or change audio playback.

Only the checked PE32 game builds and 59.9 to 60.1 Hz limiter settings are
eligible. GF, other callers, auto notes and unmatched builds retain the
original path. For a one-session comparison use
`gamestart-v6-dm.bat -p timing.dm_subframe=false`. With `-p timing.stats=true`
the console also shows counts by signed delta correction from -2 to +2 ticks.
These count lanes with a manual candidate on that frame, not scored notes.

Naive uses Windows logical virtual-key codes. Dedicated arrow, Home/End,
Page Up/Down and Insert/Delete keys keep extended navigation identities in
both metadata and displayed names, even if the keyboard layout returns a
keypad scan code. Existing arrow bindings need no migration. Keep NumLock on
when binding separate keypad digits with Naive. Windows reports keypad
navigation as the same logical navigation keys with NumLock off (or temporary
Shift remapping); select Raw when physical-key separation is required.

## Optional CardIO readers

In config.exe's GFDM tab, check **Enable CardIO readers (restart required)**,
or set `cardio.enabled=true` in the selected version/mode configuration.
The option defaults to false, including when omitted. Only an enabled game
launch calls the optional stock-EAMIO CardIO extension and starts its worker.
Config.exe only saves the option; it does not start the CardIO worker or scan
readers. Restart the game to apply a change.

This initial implementation is pending physical-reader/gameplay testing.
It accepts CardIO HID usage page 0xffca with eight-byte ISO15693 (usage 0x41)
or FeliCa (0x42) value arrays. It is not a PC/SC or serial/SpiceAPI backend.
UID bytes are retained in firmware order and card technology is mapped to
EAMIO explicitly. No card-ID file is written or generated by CardIO.

Physical readers occupy source slots P1 then P2 in discovery order. Their device paths remain
reserved until process exit, so reconnecting P1 cannot move an existing P2.
At most two distinct paths are accepted per process; restart after replacing
both readers or changing their source order. In GF, new CardIO events from either
source go to **P1 with NumLock off** or **P2 with NumLock on**, matching EAMIO's
keypad multiplexing direction. The selection is sampled when a new tap is consumed;
changing NumLock does not move or remove an already inserted card. An occupied
target retains its current card until the game ejects it. File-card routing is
unchanged. DM keeps its single P1 reader and ignores NumLock for CardIO. A reader's separate
keyboard/keypad interface still uses the existing EAMIO keypad selection.
Existing card-file/keypad behavior remains available when no physical event
is pending, and missing/busy readers are nonfatal. Update the matching
gfdmhook1.dll, eamio.dll and config.exe together; custom EAMIO DLLs without
the optional extension retain their previous behavior and log a warning
only when CardIO was requested.

Reports are received on a worker outside game/UI threads. Repeated identical
UID reports are deduplicated until a zero UID, disconnect, changed UID or a
full second without a valid report. The silence threshold is a tap heuristic;
firmware without removal reports can coalesce faster taps or repeat slow held reports.
Each player has a bounded queue of 16 taps. Events force a sensor-low interval,
then keep a stable UID/type available until read; the high pulse lasts at least
250 ms, followed by a low interval. That backend pulse is separate from the
logical inserted card: the GFDM hook retains its UID/type and inserted sensors
until the game explicitly ejects it, including across title-to-entry transitions.
Further taps are drained without replacing an active CardIO card. IC CARD CHECK
intentionally keeps green OK until START exits; its exit/eject permits the next
CHECK session without restarting the reader.
If a queue fills, additional new taps are dropped with a warning; remove and
tap again. Hardware/driver behavior, UID order, real login/save and TEST
transitions still need validation with an actual reader and card. The user confirmed
V4 GF title scanning and repeated CHECK exit/re-entry on the preceding presence
fix; the new NumLock routing and other versions remain pending physical acceptance.

`gfdmhook1` provides a shared BT5 startup path for the 32-bit classic Guitar
Freaks & DrumMania V4-V8 runtimes. Inject it into the matching `gdvN.exe`;
the original `boot.dll` still starts AVS, with P3IO emulated through BT5 IO.

Extract `gfdm-vN.zip` into a directory containing that version's original
`gdvN.exe`, `boot.dll`, `game.dll` and supporting libraries. Keep the existing
data directory at its original relative location. Start Asphyxia CORE, then
run `gamestart-vN-gf.bat` or `gamestart-vN-dm.bat`. Each launcher selects its
mode-specific configuration: `gfdm-vN-gf.conf` or `gfdm-vN-dm.conf`.
The hook supplies the version/mode identity and redirects native storage settings.
The original boot module constructs the AVS configuration in memory. Launchers
need no `-I` or `-b` XML arguments and no XML files need to be installed or edited.
The two configuration files include the configuration comments; no generic
`gfdm-vN.conf` is shipped.

For a verified shared unpacked store, put the five program directories beside
one `data` directory and set `layered.enabled=true` in their configurations.
The shared content objects are selected through a separate manifest and original
metadata for each version. The same x86 binaries support both layouts, including MIDI. Both layered
options default to false in ordinary packages; existing configurations that
omit the keys have the same defaults. Disabled routing needs the complete
original PAK layout. A zero-PAK shared store cannot be switched back just by
changing this flag. Restart the game after changing it.
See [layered data](layered-data.md) for the required layout, exact-module checks,
startup verification, caching and validation boundaries.

| Version | Executable | GF / DM models | Default GF / DM security codes |
| --- | --- | --- | --- |
| V4 | gdv4.exe | G33 / G32 | GCG33JAA / GCG32JAA |
| V5 | gdv5.exe | H33 / H32 | GCH33JAA / GCH32JAA |
| V6 | gdv6.exe | I33 / I32 | GCI33JAA / GCI32JAA |
| V7 | gdv7.exe | J33 / J32 | GCJ33JBA / GCJ32JBA |
| V8 | gdv8.exe | K33 / K32 | GCK33JBA / GCK32JBA |

The hook selects its profile from the complete executable basename and rejects
unknown executables. The default security code follows both version and `-g`
mode; an explicit `security.mcode` still overrides it.

Hook and AVS logs appear in the inject console by default. No hook log file is
created automatically. Add `-Y` to a launcher to also write `log.log`, or
`-Y "my log.txt"` to choose a filename. Relative paths use the launcher's working
directory; quote paths containing spaces. The file is replaced on each launch
and contains both inject and hook output. Console output remains enabled.
For example, run `gamestart-v4-dm.bat -Y` or
`gamestart-v4-dm.bat -Y "logs/session.log"` (create `logs` first).
`-D` retains inject's debugger forwarding without duplicate hook messages.
Existing `gfdm-vN-hook.log` files are retained but no longer updated. Native
game-owned files such as `assert.log` are independent of this option.

Storage is always separated by launch mode beneath the
executable directory: `DEV/GF` with `-g`, or `DEV/DM` otherwise. Each mode has
its own `CACHE`, `CONF` and `TMP`, including `CONF/NVRAM`, `CONF/RAW` and
`CACHE/PROXY`. There is no switch to disable this separation.
The native boot module's early `E:/CONF` (or `./CONF`) directory creation is
also redirected into that mode's `CONF` before AVS starts. The hook creates
`DEV` and the selected mode directory before entering native boot, preserving
native first-time `CONF` creation, then ensures all child directories before
AVS starts. The NVRAM/raw AVS
mount devices use those same absolute paths, independently of the working
directory. Existing shared or drive-root save directories are retained but
are no longer used; their contents are not automatically copied or merged
into either mode. Migrate any desired settings only after checking their mode.
Native `F:/TMP`, `F:/CACHE` and `F:/CACHE/PROXY` creation and the separate
`/tmp/` and `/proxy/` mounts are likewise redirected to `TMP`, `CACHE` and
`CACHE/PROXY` beneath the selected `DEV/GF` or `DEV/DM` directory. The asset
root mount remains unchanged.

COIN counts one insertion on each press edge. Holding the button does not
repeat. Like the native V4-V8 libdevice APIs, `device_get_coinstock` consumes
at most one pending coin per call and `device_get_coinstock_all` consumes
all remaining coins; subsequent reads return zero until another insertion.
Both APIs share the consumption cursor. P3IO retains the separate cumulative
16-bit board count, so consuming game credit cannot make that counter drop.
Other regions/revisions may require different security codes and EA3 identities.

## Frame pacing and input sampling

OpenGL uses absolute performance-counter deadlines, including fractional
ticks, with an independent high-resolution waitable timer where available.
Small wake-up errors do not accumulate. A miss beyond 1/8 frame or 2 ms,
whichever is smaller, restarts the schedule to avoid catch-up bursts.
The final 0.75 ms is reserved for a short spin on the high-resolution path.
The legacy fallback uses Sleep and a 2 ms guard.

The P3IO JAMMA worker waits outside the input lock. It requests a 1 ms
periodic check, independent of rendering. With `timing.jamma_events=true`
(default), a mapped keyboard or mouse change, changed report from a mapped
USB device, or relevant MIDI message can wake the worker sooner. A wake
requests a fresh sample. It cannot inject a press, consume a DM hit, advance
MIDI from a callback, or postpone the pending timer. Notification bursts
can add at most one early poll per timer and one per 1.5 ms. The timer
covers missing events, Naive input through GetAsyncKeyState, and MIDI
pulse deadlines. Driver and scheduler delays still apply.

After 50 ms without active digital input the worker can combine two quiet
samples into one hardware reply. It only does this on a regular high-resolution
timer wake within 2 ms of the previous reply. It still samples on both wakes
and reports activity immediately. There is no extra wait for a pressed button,
a release, or a direct game read. The reader keeps getting regular updates
even while idle. Avoid removing its wait, since an unbounded loop can starve
the game thread.

Use the matching geninput.dll and gfdmhook1.dll together. The optional
`open_input_event` export snapshots the loaded bindings. An older input
DLL, no bindings, or a relative, offline or unidentified analog axis keeps
the previous periodic path. This avoids integrating a relative control more
than once. For a one-session comparison with the previous limiter use
`gamestart-v6-dm.bat -p timing.jamma_events=false`. The switch is independent
of DM subframe judgement. Restart after changing bindings.

Keep `gfx.frame_rate_limit=60` for normal play. A value of zero disables the
OpenGL limiter and can make frame-driven game logic run too fast once input
polling no longer limits performance; `gfx.forced_refresh_rate` alone does not
limit the OpenGL presentation rate.

For a one-run check add `-p timing.stats=true` to the game launcher. Every
300 main-window swaps the console reports mean and maximum intervals after
SwapBuffers, the count over 25 ms, and the JAMMA worker wake count and
maximum gap. The `early` count is a subset of wakes. Subtract `idle merges`
from wakes to estimate completed JAMMA reads. A merged read can straddle
two reporting periods. Startup, loading, pauses and window switches are included.
These are process measurements, not display scan-out or hit latency.
Statistics default to off. Leave `-Y` off when comparing timings.

Raw Input enumerates keyboards and mice once at startup. Subsequent changes
add or remove only the affected handle. Windows entries without a persistent
device name are not individually bindable. A USB controller arrival no longer
rescans every keyboard or holds the input lock during driver discovery.
Each USB connection has its own completion key, so late packets cannot
disconnect a replacement device. A warning ending in 0000048f means Windows
reported a disconnected device. The warning gives its class and VID/PID
without the serial number. If it recurs, use those values to identify which
physical or virtual interface is disappearing.

USB HID reports wake the completion-port worker directly. Button bindings in
the same collection share a successful decode until the report changes.
Update geninput.dll and eamio.dll together to synchronize keypad and sensor
reads with report replacement. MIDI polling
visits active notes only and skips the clock read when all ports are idle.

## Display and configuration

The GFDM page in `config.exe` displays the selected version/mode configuration
filename. It recognizes the package's versioned launcher, then the unique matching
`.conf` beside the tool, including when testing an extracted package without the
original game executable or with a stray V4 configuration from an older tool. If several
versions cannot be distinguished, the page stays disabled instead of guessing V4.
Saving preserves existing comments, blank lines, line endings and unrelated
settings. Existing comments are never replaced with template text. Duplicate
editable keys are consolidated using the value selected in the configurator;
commented-out settings remain comments. New files and missing settings receive
English descriptions and documented defaults.
The GFDM page provides three display modes, saved independently in the selected
version/mode file as `gfx.fullscreen`. Restart the game after changing it.
For a one-run fullscreen stretch override: `gamestart-v5-gf.bat -p gfx.fullscreen=2`.

| Value | Display mode |
| --- | --- |
| `0` | Fixed-size framed window |
| `1` | Fullscreen, preserve 4:3 with black bars (default) |
| `2` | Fullscreen, stretch to fill |

Old `false`/`true` values remain readable as `0`/`1`. The configuration tool
saves the numeric value. Missing or invalid values default to `1`. Removed
`3`/`4` settings migrate to `1`/`2` when loaded and saved. The logical game
dimensions and projection stay intact;
the GFDM hook maps the OpenGL viewport and scissor to the output rectangle. At
1920x1080, 4:3 content occupies 1440x1080 with 240-pixel side bars. Stretching
fills the display and changes the aspect ratio. Scaling rasterizes at the output
size; it does not add detail to the original textures.

Modes 1/2 use the original libsystem fullscreen lifecycle on the primary display,
requesting the current desktop pixel dimensions and the configured refresh rate
(`0` retains the current refresh). This lets the hook enforce fit/stretch without
depending on the monitor's low-resolution scaling policy. Native finalization
restores the saved desktop mode. An unsupported fullscreen request falls back to
a window. The separate Borderless modes have been removed after reports of
song-video playback failures; use fullscreen mode `1` or `2`.

OpenGL mapping applies to the game window's default framebuffer; helper windows
and offscreen framebuffers retain their own coordinates. Black-bar clearing
preserves GL state. The hook handles resize/display/DPI messages and context
recreation. An early GFDM-only native-window wrapper requests per-monitor DPI
awareness before window creation, respecting an already established DPI policy.
Real gameplay/BGA, focus recovery, mixed-DPI monitors and high-refresh latency
still need hardware testing; passing build/rendering probes does not establish
those results. Existing graphics and HID report implementations remain unchanged.

GF `Pick A` and `Pick B` are two controller binding slots for the same game
Pick input, for controllers with separate up/down strum switches. Bind either
or both as needed; both feed the native Pick signal for that player. Pick B
does not trigger Wail. Existing saved A/B bindings retain their indices.
Holding either switch keeps Pick held; overlapping switches remain one held
Pick until both are released. No extra pulses or automatic repeats are added.

## MIDI controllers


MIDI 1.0 input ports are available in the normal buttons binding dialog for
both GF and DM. Connect the controller, close other applications using its
MIDI port, choose an action in config.exe and use the regular binding button.
Strike the pad or press the key/pedal, then save. Use the regular binding
button rather than the Naive keyboard button for MIDI. No MIDI-to-keyboard
utility or game configuration option is required. `input.keyboard=false`
does not disable configured input mappings, including MIDI.

Device labels start with `MIDI:`. Controls are shown as `MIDI Ch 10 Note 38`
or `MIDI Ch 10 CC 4`; channels are numbered 1-16, note/CC numbers 0-127.
Mappings use the existing `%APPDATA%/DJHACKERS/gf.bin` or `dm.bin` format.
They identify ports by the Windows device interface rather than enumeration
order. For drivers without interface names, a manufacturer/product/name
fallback is used; indistinguishable duplicate legacy ports can require
rebinding after their order changes. No other application's mappings are
imported.

DM notes produce separate queued hits even when Note Off is very early,
missing or overlaps the next Note On. GF notes can stay held until Note Off;
Note On with zero velocity also releases a note. An isolated hit stays visible
for 20 ms. During runtime a new queued hit can end the preceding pulse early,
with a release phase of at least 2 ms to keep distinct edges. Binding capture
retains its full 20 ms high/low phases for its 17 ms sampling timer. Pulse
timing uses QueryPerformanceCounter, avoiding coarse GetTickCount64 deadlines.
After a MIDI port starts, the backend requests 1 ms timer resolution to improve
fallback sleep granularity, and releases that request at
shutdown. Scheduler, driver and game-frame delays still apply; this is not a
guarantee of 1 ms end-to-end latency. Very fast bursts can still queue; the queue is bounded
and overflow is logged. These timings require real controller/game validation
for a particular kit, especially rapid rolls and simultaneous pads.

Ordinary CC 0-119 controls offer a button at values 64-127 and a separate
0-127 value for advanced range bindings. Pedals with the opposite polarity
or a different threshold can use an advanced value-range binding. Pitch bend
is exposed as a 0-16383 value (center 8192). Notes are digital game actions;
strike velocity is not sent to the game as pressure. SysEx, MIDI 2.0 and
polyphonic/channel aftertouch are not mapped. All Sound Off/All Notes Off
clear the affected channel's notes; Reset All Controllers resets CC/pitch.

Port scanning/opening runs on a worker, so a slow MIDI driver does not block
the configuration window or input mapper. Ports are retried approximately
every two seconds, including reconnects and ports previously busy in another
application. Unplugging clears input when the next scan observes the removal.
Driver close/reset runs outside input locks. Shutdown waits for the worker
and driver calls to finish; a driver that never returns can still delay exit.

The backend is a separate C adapter to geninput's existing device interface.
spice2x's MIDI implementation was reviewed for behavior (including its drum
mode, asynchronous enumeration and callback-safe teardown), but its GPLv3
source is not copied into this Unlicense repository. Existing game/P3IO and
mapping serialization contracts remain in use. Tests cover synthetic MIDI
messages through the production mapper and binding snapshots; physical MIDI
hardware and complete game songs have not been verified.

GF `Pick A` and `Pick B` are two controller binding slots for the same game
Pick input, for controllers with separate up/down strum switches. Bind either
or both as needed; both feed the native Pick signal for that player. Pick B
does not trigger Wail. Existing saved A/B bindings retain their indices.
Holding either switch keeps Pick held; overlapping switches remain one held
Pick until both are released. No extra pulses or automatic repeats are added.

For GF the buttons page lists RGB, Picks and Wail for both players before Start
and Effector. Each Effector CCW row follows its CW row. Existing binding files
retain their original action indices.

Do not mix libraries from different game images, or layer this over an old
replacement `libdevice.dll` which supplies its own identity and input backend.

V5-V8 retain native roundplug signature checks using the emulator's matching
payloads: V5-V7 use UDONHRKI, V8 uses SHAMOSAN, and white plugs use E-AMUSE3.
Only V4 uses the historical security compatibility
exports. The decoder-pointer guard with V4-specific offsets is enabled only
for V4; those offsets are never applied to V5-V8. All versions keep the original
`device_initialize` export, including the additional V7/V8 argument.

For registration-free video decoding, the versioned package includes a
compatible **32-bit** decoder as `CLVSD.ax` beside `inject.exe` and `gdvN.exe`.
The hook resolves that file from the game executable directory and creates the
native DirectShow decoder through `DllGetClassObject`; it never calls
`DllRegisterServer` or changes COM registration. This also works when the
launcher's working directory differs. Keep any decoder dependencies beside the
AX.

V4-V6 request decoder class `8ACD52ED-9C2D-4008-9129-DCE955D86065`
(for example, the matching CLVSD 6 release). V7/V8 first try
`37991D68-42A3-40E3-8C05-037170E1A42A`, then the older class. V4-V6 packages
include the old-class AX; V7/V8 packages include the new-class AX. A newer AX
which only exposes the second class cannot satisfy V4-V6. Class identities are
not remapped. Other COM objects retain native activation, and a missing,
invalid or incompatible local decoder falls back to existing registered
activation.
The older-class AX is selected for V4-V6. The newer-class AX is selected for
V7/V8. Native fallback from the newer class to the older class occurs only when
creation of the newer class fails; a successfully created filter that later
fails to render video does not trigger that class fallback.
The hook log reports successful local creation, loading errors, and unsupported
classes. Add or replace the AX only with the game stopped; loading is attempted
once per process and the module remains loaded until exit.

The same package includes the generic bemanitools mapper UI. Run
`config-gf.bat` or `config-dm.bat` to configure the requested Buttons list and
the Network/card-reader tab; the hook loads the matching `gf.bin` or `dm.bin`
mapping from the normal `%APPDATA%\\DJHACKERS` location at startup.

Edit `gfdm-v4-gf.conf` or `gfdm-v4-dm.conf` before the first run. `eamuse.server`
should point at the Asphyxia CORE endpoint. DM V4 uses game code G32 and GF V4
uses G33, so the launchers select different default security mcodes. The
default IDs are the same valid test IDs used by the other BT5 hooks. V4
security codes differ between PCB images; if the game shows a roundplug error,
set `security.mcode` to the eight-character code reported by that image.
If Asphyxia is bound to a non-loopback address, change `eamuse.server` in both
files to that address and port (for example `10.9.0.156:80`).

The TEST menu's BIOS date uses the legacy Windows `SystemBiosDate` registry
value when available, then falls back to `System\\BIOS`'s `BIOSReleaseDate`
on newer PCs. If neither provides valid text, it displays `UNKNOWN`. This
avoids the original V4 reader's uninitialized text on a failed registry read.

V4-V7's native EA3 XRPC workspace defaults to 4 KiB. The hook raises its minimum
to 64 KiB before `ea3_boot`, using a deep copy of the configuration and
preserving larger configured values. This allows Asphyxia CORE service lists
to expand into AVS property nodes without startup error `5-2002-0000`.
V4-V6 import EA3 from `libavs-win32.dll`; V7 uses `libavs-win32-ea3.dll`.
Both initial and late-loaded consumers are covered. V8 keeps its original EA3
configuration. A successful service
discovery does not by itself validate card login or score saving.

`eamuse.pcbid` supplies the complete system/network identity, matching the
IIDX launcher convention. The hook sets V4's `/env/profile/sysid` to that
validated 20-character value when the device layer publishes it, so TEST,
the shared identity APIs and EA3 initialization all use the same PCBID.
The default `0101020304050607086F` displays as `0101-0203-0405-0607-086F`.
This also replaces V4's native fixed `0140` prefix and ROM-byte permutation.
`eamuse.eamid` independently supplies the white roundplug ROM and its EEPROM
signature; `eamuse.pcbid` also supplies the black roundplug ROM and signature.
Each setting accepts exactly 20 hexadecimal digits, case-insensitively. The
hook uses the configured bytes as supplied. A value of the wrong length or a
value containing non-hexadecimal characters uses the built-in default ID.
The injected V4 boot path initializes EA3 from the system identity, rather
than taking the network PCBID from the built-in boot configuration's legacy identity node.
HARDWARE ID is derived separately from the selected network adapter's MAC.

All V4-V8 profiles, in both GF and DM modes, expose one network adapter to the
game through the shared `adapter.override_ip` configuration. The hook also
filters consumers loaded after boot, so late network libraries use the same
selected adapter. By default it selects the
adapter used by Windows' default route. Use `adapter.override_ip` when the game
cannot start on a machine with multiple network adapters, including VPN or
virtual adapters. Set it to the IPv4 address of the adapter used to reach your
server; only that adapter is exposed to GFDM. Leave it empty when automatic
selection works.

V4-V8's original DHCP network checks reject a local 192.168/16 address even
when the server runs on the same computer. The hook corrects this check
in memory and retains genuine EA3 errors instead of masking them as 2000(0).
Missing gateway and missing netmask checks remain active, as does the APIPA
(169.254/16) check in V5-V8. V4 originally has no separate APIPA check.
This requires a fresh game start. Both `GFDM LAN: patched` messages,
for `libshare-pj.dll` and `libeamusement.dll`, confirm the corrections applied.
Unknown PE/export/code signatures are warned about and left unchanged.
Each version has independently verified profiles. Original DLL files and IP settings are not modified;
`adapter.override_ip` continues to select a real local adapter, not the server.
Isolated native-function and patcher tests do not establish complete gameplay
acceptance on a remote LAN machine.

The earlier V6-only LAN update did not apply these corrections to V4/V5/V7/V8.
If V4 still reports 5-2002-0000 after both corrections are logged, retain its
complete startup output with `gamestart-v4-gf.bat -Y "v4-network.log"`
(or the DM launcher). The real EA3 failure is no longer hidden behind 2000(0);
its cause cannot be determined from the error number alone. Preserve the
configured server port and check server-side request logs alongside that file.

The configurator reads device display names from Windows' cached device
properties. It avoids USB product/manufacturer string requests that can each
time out for several seconds on some devices. Device paths, controls, bindings,
Raw Input, Naive and existing HID device behavior are unchanged by this metadata adapter.

The built-in keyboard fallback is disabled by default. In `config.exe`, open
**GFDM** and check **Enable built-in keyboard fallback** only when needed.
This saves `input.keyboard` in the current version's GF or DM configuration
beside the configurator. Leave it off after configuring IO bindings. Explicit
command-line `-p input.keyboard=true` still overrides the saved setting.
Configured Raw Input, Naive and EAMIO bindings continue to work independently.

In `config.exe`, select an action in **Buttons** and use **Naive...** to bind a
Windows virtual key from any keyboard, or **Naive many...** to bind consecutive
actions. These bindings use `GetAsyncKeyState`, following spice2x's Naive input
mode, and respond in both foreground and background, including while another
window has focus. **Bind...** continues to bind a particular Raw Input/HID device.
Both kinds can coexist in the existing `gf.bin` / `dm.bin` mapper files; updating
the tools does not convert existing bindings. Key names carry a `(Naive)` suffix.

The **Naive keyboard (all devices)** entry is also available as an e-amusement
keypad device. Use NumLock for numeric keypad digits as usual. Windows virtual
keys distinguish left/right Shift, Ctrl and Alt, but combine main Enter with
keypad Enter; either Enter key therefore activates the Naive keypad's `00`.
Escape cancels the binding dialog. Keys held while opening that dialog must be
released and pressed again. Binding capture also works in the background.
Naive applies to mapper/EAMIO input;
the hook's separate built-in fallback keys are still controlled by
`input.keyboard`. Disable that fallback when using only configured bindings.

GF's **Effector (Clockwise)** buttons retain the existing Effector bindings.
Each new press rotates one step through the native `0, 1, 2, 3, 0` phase
sequence; releasing or holding the button retains the position. The appended
**Effector (Counterclockwise)** buttons rotate in the opposite direction.
Bind these independently for each player. With `input.keyboard=true`, W/E
provide clockwise/counterclockwise fallback input for player 1.

The two existing Effector analog bindings also control this rotary position.
They use geninput's persistent circular position, with each quarter of its
normalized revolution advancing one native phase. Relative-axis sensitivity
remains configurable in the Analogs tab. Moves crossing multiple phases are
queued and exposed one adjacent phase per rendered input frame; repeated
getters cannot consume extra steps. Gameplay encodes phase as `2*right+left`;
the TEST input check reverses those weights, so its clockwise display is
`0, 2, 1, 3, 0`. The game maintains a separate six-position sound-effect
selection (`0` through `5`); the TEST value is not that selection.

The configured **Debug S/W: Auto Play** and **Debug S/W: Disable Menu Timer**
buttons toggle the native software debug parameters `autoplay` and `neverend`
in V4-V8. Press once to enable, release and press again to disable; holding a
button does not repeatedly toggle it. Both start disabled in each new process.
With `input.keyboard=true`, F3 and F4 provide the same two actions as fallback
keys; configured mapper bindings remain available with that fallback disabled.
Other debug parameters retain their native values. These actions do not set
the cabinet's hardware DIP switches or navigate a debug menu. The native
`neverend` parameter is also read by game flows beyond menu countdowns.

V4's main display uses OpenGL. The hook keeps `GetClientRect` reporting the
actual window size, including during focus changes; the shared IIDX D3D9
back-buffer-size override is bypassed for GFDM. This prevents a zero-sized
drawable from leaving the last frame frozen after switching windows.

V4-V8 keep the native DirectSound renderer and game sound-volume settings.
The hook selects libbmsd's native option to skip legacy Windows master-volume
control when the game requests it. Digital and HDMI outputs can lack the
WinMM speaker mixer line that this old setup requires; that failure otherwise
prevents the sound engine from starting. Adjust Windows output/session volume
normally. Existing special rendering options are preserved, and the hook logs
the actual native sound initialization result.

V4 uses the AVS boot implementation shipped with the game, and V5-V8 retain the same seven-argument AVS boot ABI. The package uses
the AVS1002 build family for its named imports; this is an ABI/build selector,
not a claim that every game ships AVS 2.10.2. V5/V6 ship 2.7.1, V7 2.10.2
and V8 2.12.0. The original AVS libraries stay in place, including the separate
`libavs-win32-ea3.dll` required by V7/V8.

V5-V7 error screens require the game's native `../sys/infodisp.exe` companion.
Keep it in the expected sibling directory; a missing executable can leave
the native error screen waiting indefinitely. V8 renders errors internally.
On fresh NVRAM, `2500(1)` is the native initialization confirmation; press
TEST once the error screen appears. V4 originally sets `NVRAM_CLEAR=1` again
after that acknowledgement, so leaving TEST repeats the notice until a process
restart. The V4 game consumer hook clears this flag only after acknowledgement,
with valid native backup data, `NVRAM_ERROR=0` and no native save errors. It does
not clear or rewrite save data. V5-V8 already clear the flag themselves and keep
their native behavior. The real `2500(0)` data-error path is preserved.
See [backup initialization evidence and verification](backup-initialization.md).
A zero-byte `info.bin.new` is normal
after a successful AVS mount and does not establish NVRAM corruption.

The hook also installs the V4 `libdevice` security-status compatibility layer.
The original Gitadora V4 hook reports status `0x101` for the black roundplug
and `0x100` for the white roundplug; V4 rejects a boolean “present” response
(`1`) with `5-1503-0001`. The P3IO emulator still supplies the ROM and signed
EEPROM bytes, while these status values preserve the game-facing contract.

## Persistent play settings

The persistent timer freeze and song-unlock settings have been removed. Legacy
`game.freeze_timer` and `game.unlock_music` entries are ignored. Existing bound
debug Auto Play/Neverend inputs retain their previous behavior.
