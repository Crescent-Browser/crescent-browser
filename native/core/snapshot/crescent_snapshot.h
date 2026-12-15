/* Copyright 2026 Crescent Authors. MIT License.
 *
 * The C interface of the snapshot core (docs/page-snapshots.md, native/core/snapshot/README.md), for the phone's CrescentCore package.
 *
 * Plain C types only, as crescent_sync.h: no C++ exceptions cross this boundary, results are UTF-8 in a crescent_buffer the caller frees with
 * crescent_buffer_free(). What the writer decides (a refused page, the notes) is in the result JSON, not the status.
 *
 * Built with libwebp (webp.cc): the phone vendors it at the revision Chromium ships (third_party/libwebp, README.chromium).
 */
#ifndef CRESCENT_SNAPSHOT_H_
#define CRESCENT_SNAPSHOT_H_

#include "../sync/crescent_sync.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Bumped when a struct or function of this header changes incompatibly. */
#define CRESCENT_SNAPSHOT_ABI_VERSION 1
/* The file format this library writes and the newest major version it reads. */
#define CRESCENT_SNAPSHOT_FORMAT_MAJOR 1
#define CRESCENT_SNAPSHOT_FORMAT_MINOR 0

typedef enum crescent_snapshot_image_kind {
  CRESCENT_SNAPSHOT_PHOTO = 0,   /* a photo or video frame: lossy WebP */
  CRESCENT_SNAPSHOT_GRAPHIC = 1  /* text, UI, charts, flat colour: lossless WebP unless that is over three times the lossy size */
} crescent_snapshot_image_kind;

/* One decoded picture: straight (not premultiplied) RGBA, 8 bits per channel, rows of exactly width * 4 bytes. Scale it to at most 1000 pixels wide
 * first; wider ones are scaled down here. The core copies what it needs; the caller keeps ownership. */
typedef struct crescent_snapshot_image {
  const char* id;       /* NUL-terminated: the extractor's "src" for it */
  crescent_snapshot_image_kind kind;
  int32_t width;
  int32_t height;
  const uint8_t* rgba;  /* width * height * 4 bytes */
} crescent_snapshot_image;

/* [implemented] */
CRESCENT_API int crescent_snapshot_abi_version(void);

/* [implemented] Writes a snapshot from the extractor's JSON (`extract`, `extract_size` bytes of UTF-8) and its images.
 * `limits` is NULL for the defaults, or UTF-8 JSON overriding some of them: {"maxBytes":…, "maxText":…, "maxImages":…, "maxShots":…}.
 * On CRESCENT_OK:
 *   - `html` holds the file (UTF-8), or is empty when the page was refused;
 *   - `info` holds {"ok":true,"bytes":N,"images":N,"shots":N,"leftOut":N,"text":N,"notes":["…"]} or {"ok":false,"error":"<CODE>"} with the codes
 *     BAD_INPUT, BAD_VERSION, NO_CONTENT and TOO_LARGE.
 * Either buffer may be freed with crescent_buffer_free() whatever the outcome. */
CRESCENT_API crescent_status crescent_snapshot_write(const char* extract, size_t extract_size, const crescent_snapshot_image* images, size_t image_count,
                                                     const char* limits, crescent_buffer* html, crescent_buffer* info);

/* [implemented] What a file says about itself before it is shown: `info` holds
 * {"ok":true,"major":1,"minor":0,"canShow":true,"source":"…","captured":"…","site":"…","title":"…","mode":"page"}, or {"ok":false} for a file that isn't
 * a Crescent snapshot. canShow is false for a newer major version: say the app needs an update. */
CRESCENT_API crescent_status crescent_snapshot_inspect(const uint8_t* file, size_t size, crescent_buffer* info);

#ifdef __cplusplus
}  /* extern "C" */
#endif

#endif  /* CRESCENT_SNAPSHOT_H_ */
