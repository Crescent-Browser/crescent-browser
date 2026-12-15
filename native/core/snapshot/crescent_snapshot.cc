// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/snapshot/crescent_snapshot.h"

#include <cstdlib>
#include <cstring>
#include <new>
#include <type_traits>
#include <string>
#include <vector>

#include "native/core/snapshot/snapshot.h"
#include "native/core/snapshot/webp.h"
#include "native/core/sync/json.h"

namespace {

using crescent::sync::Json;

bool Fill(const std::string& bytes, crescent_buffer* out) {
  out->data = static_cast<uint8_t*>(std::malloc(bytes.size() + 1));
  out->size = 0;
  if (!out->data) return false;
  if (!bytes.empty()) std::memcpy(out->data, bytes.data(), bytes.size());
  out->data[bytes.size()] = 0;
  out->size = bytes.size();
  return true;
}

bool ReadLimits(const char* text, crescent::snapshot::Limits* limits) {
  if (!text) return true;
  Json value;
  try {
    value = crescent::sync::ParseJson(text);
  } catch (const crescent::sync::ProtocolError&) {
    return false;
  }
  if (!value.is_object()) return false;
  auto read = [&](const char* key, int64_t low, int64_t high, auto* field) {
    const Json* v = value.Get(key);
    if (!v) return true;
    if (!v->is_int() || v->as_int() < low || v->as_int() > high) return false;
    *field = static_cast<std::remove_pointer_t<decltype(field)>>(v->as_int());
    return true;
  };
  return read("maxBytes", 64 * 1024, 64ll * 1024 * 1024, &limits->max_bytes) && read("maxText", 1000, 10'000'000, &limits->max_text) &&
         read("maxImages", 0, 1000, &limits->max_images) && read("maxShots", 0, 100, &limits->max_shots);
}

}  // namespace

extern "C" {

int crescent_snapshot_abi_version(void) { return CRESCENT_SNAPSHOT_ABI_VERSION; }

crescent_status crescent_snapshot_write(const char* extract, size_t extract_size, const crescent_snapshot_image* images, size_t image_count,
                                        const char* limits_json, crescent_buffer* html, crescent_buffer* info) {
  if (!html || !info) return CRESCENT_ERR_INVALID_ARGUMENT;
  html->data = nullptr;
  html->size = 0;
  info->data = nullptr;
  info->size = 0;
  if (!extract || (image_count && !images)) return CRESCENT_ERR_INVALID_ARGUMENT;
  try {
    crescent::snapshot::Limits limits;
    if (!ReadLimits(limits_json, &limits)) return CRESCENT_ERR_INVALID_ARGUMENT;
    std::vector<crescent::snapshot::Image> decoded;
    decoded.reserve(image_count);
    for (size_t i = 0; i < image_count; ++i) {
      const crescent_snapshot_image& in = images[i];
      if (!in.id || in.width <= 0 || in.height <= 0 || !in.rgba) return CRESCENT_ERR_INVALID_ARGUMENT;
      const uint64_t bytes = static_cast<uint64_t>(in.width) * static_cast<uint64_t>(in.height) * 4;
      if (bytes > 200ull * 1024 * 1024) return CRESCENT_ERR_INVALID_ARGUMENT;
      crescent::snapshot::Image image;
      image.id = in.id;
      image.kind = in.kind == CRESCENT_SNAPSHOT_GRAPHIC ? crescent::snapshot::ImageKind::kGraphic : crescent::snapshot::ImageKind::kPhoto;
      image.width = in.width;
      image.height = in.height;
      image.rgba.assign(in.rgba, in.rgba + bytes);
      decoded.push_back(std::move(image));
    }
    crescent::snapshot::WebpEncoder encoder;
    const crescent::snapshot::Result result =
        crescent::snapshot::Write(std::string_view(extract, extract_size), decoded, encoder, limits);
    Json out = Json::MakeObject();
    out.Set("ok", result.ok);
    if (result.ok) {
      out.Set("bytes", static_cast<int64_t>(result.html.size()));
      out.Set("images", result.images);
      out.Set("shots", result.shots);
      out.Set("leftOut", result.left_out);
      out.Set("text", static_cast<int64_t>(result.text));
      Json notes = Json::MakeArray();
      for (const std::string& note : result.notes) notes.Push(note);
      out.Set("notes", std::move(notes));
    } else {
      out.Set("error", result.error);
    }
    if (!Fill(result.html, html) || !Fill(crescent::sync::CanonicalJson(out), info)) {
      crescent_buffer_free(html);
      crescent_buffer_free(info);
      return CRESCENT_ERR_OUT_OF_MEMORY;
    }
    return CRESCENT_OK;
  } catch (const std::bad_alloc&) {
    crescent_buffer_free(html);
    crescent_buffer_free(info);
    return CRESCENT_ERR_OUT_OF_MEMORY;
  } catch (...) {
    crescent_buffer_free(html);
    crescent_buffer_free(info);
    return CRESCENT_ERR_INTERNAL;
  }
}

crescent_status crescent_snapshot_inspect(const uint8_t* file, size_t size, crescent_buffer* info) {
  if (!info) return CRESCENT_ERR_INVALID_ARGUMENT;
  info->data = nullptr;
  info->size = 0;
  if (!file && size) return CRESCENT_ERR_INVALID_ARGUMENT;
  try {
    const crescent::snapshot::Info parsed =
        crescent::snapshot::Inspect(std::string_view(reinterpret_cast<const char*>(file), file ? size : 0));
    Json out = Json::MakeObject();
    out.Set("ok", parsed.ok);
    if (parsed.ok) {
      out.Set("major", parsed.major);
      out.Set("minor", parsed.minor);
      out.Set("canShow", parsed.can_show);
      // strings from a file are shown, never trusted: only valid UTF-8 goes back (CanonicalJson refuses anything else)
      auto text = [&](const char* key, const std::string& value) { out.Set(key, crescent::sync::ValidUtf8(value) ? value : std::string()); };
      text("source", parsed.source);
      text("captured", parsed.captured);
      text("site", parsed.site);
      text("title", parsed.title);
      text("mode", parsed.mode);
    }
    if (!Fill(crescent::sync::CanonicalJson(out), info)) return CRESCENT_ERR_OUT_OF_MEMORY;
    return CRESCENT_OK;
  } catch (const std::bad_alloc&) {
    crescent_buffer_free(info);
    return CRESCENT_ERR_OUT_OF_MEMORY;
  } catch (...) {
    crescent_buffer_free(info);
    return CRESCENT_ERR_INTERNAL;
  }
}

}  // extern "C"
