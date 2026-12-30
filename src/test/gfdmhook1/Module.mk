testexes += gfdm-profile-test

testexes += gfdm-power-test
srcdir_gfdm-power-test := src/test/gfdmhook1
src_gfdm-power-test := power-test.c

testexes += gfdm-lan-test
srcdir_gfdm-lan-test := src/test/gfdmhook1
src_gfdm-lan-test := lan-test.c

testexes += gfdm-mplay-test
srcdir_gfdm-mplay-test := src/test/gfdmhook1
src_gfdm-mplay-test := mplay-test.c

testexes += gfdm-cardio-test
srcdir_gfdm-cardio-test := src/test/gfdmhook1
src_gfdm-cardio-test := cardio-test.c
libs_gfdm-cardio-test := util
ldflags_gfdm-cardio-test := -lhid -lsetupapi

testexes += gfdm-jamma-test
srcdir_gfdm-jamma-test := src/test/gfdmhook1
src_gfdm-jamma-test := jamma-test.c

testexes += gfdm-timing-test
srcdir_gfdm-timing-test := src/test/gfdmhook1
src_gfdm-timing-test := timing-test.c
libs_gfdm-timing-test := hook

testexes += gfdm-guitar-test
srcdir_gfdm-guitar-test := src/test/gfdmhook1
src_gfdm-guitar-test := guitar-test.c

srcdir_gfdm-profile-test := src/test/gfdmhook1
src_gfdm-profile-test := profile-test.c
libs_gfdm-profile-test := security

testexes += gfdm-storage-test
srcdir_gfdm-storage-test := src/test/gfdmhook1
src_gfdm-storage-test := storage-test.c

testexes += gfdm-coin-test
srcdir_gfdm-coin-test := src/test/gfdmhook1
src_gfdm-coin-test := coin-test.c

testexes += gfdm-debug-test
srcdir_gfdm-debug-test := src/test/gfdmhook1
src_gfdm-debug-test := debug-test.c

testexes += gfdm-effect-test
srcdir_gfdm-effect-test := src/test/gfdmhook1
src_gfdm-effect-test := effect-test.c

testexes += gfdm-backup-test
srcdir_gfdm-backup-test := src/test/gfdmhook1
src_gfdm-backup-test := backup-test.c

testexes += gfdm-config-test
srcdir_gfdm-config-test := src/test/gfdmhook1
src_gfdm-config-test := config-test.c
libs_gfdm-config-test := cconfig hook hooklib security util
ldflags_gfdm-config-test := -liphlpapi -lsetupapi -lws2_32

testexes += gfdm-layered-test
srcdir_gfdm-layered-test := src/test/gfdmhook1
src_gfdm-layered-test := layered-test.c
ldflags_gfdm-layered-test := -ladvapi32
ifeq ($(GFDM_MOD),1)
libs_gfdm-layered-test := gfdm-mod-codec

testexes += gfdm-mods-test
srcdir_gfdm-mods-test := src/test/gfdmhook1
cppsrc_gfdm-mods-test := mods-test.cpp
libs_gfdm-mods-test := gfdm-mod-codec
ldflags_gfdm-mods-test := -ladvapi32
cppflags_gfdm-mods-test := $(gfdm_fmt_flags) -DNOMINMAX
cxxflags_gfdm-mods-test := -std=gnu++23 -Wall

endif

testexes += gfdm-display-test
srcdir_gfdm-display-test := src/test/gfdmhook1
src_gfdm-display-test := display-test.c
ldflags_gfdm-display-test := -luser32 -lgdi32 -lopengl32
libs_gfdm-display-test := hook

testexes += gfdm-avs-config-test
srcdir_gfdm-avs-config-test := src/test/gfdmhook1
src_gfdm-avs-config-test := avs-config-test.c
