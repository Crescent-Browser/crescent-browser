# libwebp, vendored

The WebP encoder of the snapshot core (`native/core/snapshot/webp.cc`) needs libwebp. iOS has no WebP encoder of its own (ImageIO decodes WebP but cannot write it),
so the package carries libwebp, at the revision **Chromium ships**, so the desktop (which encodes with Chromium's copy, through Skia) and the phone encode alike.

| | |
|---|---|
| Upstream | https://chromium.googlesource.com/webm/libwebp |
| Revision | `68dd1c3040d500f56fe7ffb754b1813fb64b5887` (libwebp 1.6.0, "Account for rounding and carry-over in WebPRescalerNeeds64Bit.", 2026-10-09) |
| Licence | BSD-3-Clause (`LICENSE`, `PATENTS`, `AUTHORS`), listed in Settings › Licences |

## What is here

Unmodified files of `src/dec`, `src/dsp`, `src/enc`, `src/utils`, `src/webp` and `sharpyuv`: the encoder, and the decoder code it shares. Nothing of `mux`, `demux` (and their public headers), `examples`, `imageio`
or the tests. `include/webp` is a link to `src/webp`, so `#include <webp/encode.h>` works for the package and `"src/webp/…"` for libwebp's own files.

Left out, because they are for machines the phone is not: the MIPS and MSA files, and the AVX2 files (libwebp builds those with a flag SwiftPM cannot set per file; without the flag they
compile to nothing anyway). SSE2 and NEON build as they are: NEON on the phone, SSE2 in the x86-64 simulator.

## Updating

Check out the new Chromium revision (`third_party/libwebp/README.chromium` names it), copy the same directories again, delete the same variants, and change the revision above. The encoder's
settings are not here: they are in `native/core/snapshot/webp.h`, and the same on both apps.
