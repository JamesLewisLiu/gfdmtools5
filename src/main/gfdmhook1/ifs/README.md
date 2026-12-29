# ifs_layeredfs texbin codec subset

Source: https://github.com/mon/ifs_layeredfs
Revision: a0312f8a23a2a7823bdb6a0f634cb58847874c1b

This directory contains the upstream GFDM texbin codec and its required
headers, lodepng, libsquish, fmt and RapidXML. The upstream injector, archive
layer and AVS boot code are not integrated. The host adapter lives outside
this directory in mod-codec.cpp and mods.c.

Files are normalized to LF without trailing whitespace. The standalone C++23
codec omits the unused avs.hpp include. One fmt/chrono.h example comment is
translated to ASCII.

GFDM adapts texbin.cpp and texbin.hpp to reuse the inspected PNG bytes and
move texture buffers between stages. The LZ77 encoder initializes its lookup
rows on demand and checks overlapping matches without copying the dictionary.
The decoder stops once it has produced a requested prefix. The archive layout,
window size and match format are unchanged. Earlier builds read uninitialized
history, so identical pixels can have different compressed representations.
The reader now parses an existing byte span and preserves raw entries with a
zero compressed length. Writes use checked buffered output. The istring path
helper passes a standard string view for compact fmt builds.
Modified files carry notices. vendor-manifest.json records the upstream and
integrated SHA256 values.

The root repository Unlicense does not override these component licenses.
See LICENSE and dist/gfdm/IFS-MOD-LICENSES.txt for redistribution notices and
license texts. Keep that text with distributed binaries.
