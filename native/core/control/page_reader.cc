// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/page_reader.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <set>
#include <utility>

#include "native/core/control/capabilities.h"

namespace crescent::control {

namespace {

constexpr const char* kWorldName = "crescent";
constexpr const char* kEvalTimedOut = "The script did not end within ten seconds. What it did until then is not undone.";
constexpr const char* kEvalTooLarge = "The script gave back more than 1 MiB. What it did is not undone: give back less.";
constexpr const char* kPictureTooLarge = "The picture is too large to give. Without --full it is smaller.";
static_assert(kMaxEvalResult == size_t{1} << 20 && kEvalLimitMs == 10000, "the two texts above say so");

// One count for every read of the run: each read has an object group of its own, so letting go of one read's objects cannot reach another's.
std::atomic<uint64_t> g_reads{0};

const Json* Field(const Json& value, const char* key) { return value.is_object() ? value.Get(key) : nullptr; }

std::string TextField(const Json& value, const char* key) {
  const Json* field = Field(value, key);
  return field && field->is_string() ? field->as_string() : std::string();
}

bool BoolField(const Json& value, const char* key) {
  const Json* field = Field(value, key);
  return field && field->is_bool() && field->as_bool();
}

// At most kMaxEvalError bytes, cut between two characters.
std::string Shortened(const std::string& text) {
  if (text.size() <= kMaxEvalError) return text;
  size_t end = kMaxEvalError;
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
  return text.substr(0, end) + "…";
}

Json ObjectParams(const char* key, Json value) {
  Json params = Json::MakeObject();
  params.Set(key, std::move(value));
  return params;
}

}  // namespace

CdpPort::CdpPort() = default;
CdpPort::~CdpPort() = default;
bool CdpPort::TakeTab(const std::string& tab) { return acting_.insert(tab).second; }
void CdpPort::FreeTab(const std::string& tab) { acting_.erase(tab); }
ActEffects CdpPort::Effects(uint64_t /*read*/) { return {}; }
bool CdpPort::FocusInMainFrame(uint64_t /*read*/) { return true; }
void CdpPort::LetGo(uint64_t read, const std::string& method, Json params) {
  Send(read, method, std::move(params), [](CdpReply) {});
}

PageReader::PageReader(CdpPort& cdp, PageHost& pages, ReadJob job, Done done)
    : job_(std::move(job)), done_(std::move(done)), group_("crescent-" + std::to_string(++g_reads)) {
  cdp_.Open = [&cdp](const std::string& profile_dir, const std::string& live) { return cdp.Open(profile_dir, live); };
  cdp_.Send = [&cdp](uint64_t read, const std::string& method, Json params, std::function<void(CdpReply)> reply) {
    cdp.Send(read, method, std::move(params), std::move(reply));
  };
  cdp_.Close = [&cdp](uint64_t read) { cdp.Close(read); };
  cdp_.BeginAct = [&cdp](uint64_t read) { cdp.BeginAct(read); };
  cdp_.Effects = [&cdp](uint64_t read) { return cdp.Effects(read); };
  cdp_.FocusInMainFrame = [&cdp](uint64_t read) { return cdp.FocusInMainFrame(read); };
  cdp_.LetGo = [&cdp](uint64_t read, const std::string& method, Json params) { cdp.LetGo(read, method, std::move(params)); };
  cdp_.TakeTab = [&cdp](const std::string& tab) { return cdp.TakeTab(tab); };
  cdp_.FreeTab = [&cdp](const std::string& tab) { cdp.FreeTab(tab); };
  cdp_.After = [&cdp](int64_t ms, std::function<void()> task) { cdp.After(ms, std::move(task)); };
  cdp_.NowMs = [&cdp] { return cdp.NowMs(); };
  cdp_.PageTab = [&pages](const std::string& profile_dir, const std::string& live) { return pages.PageTab(profile_dir, live); };
}

// A reader that is dropped says nothing and asks nothing more. Cancel is what tells the page to let go of what it holds.
PageReader::~PageReader() = default;

std::shared_ptr<PageReader> PageReader::Start(CdpPort& cdp, PageHost& pages, ReadJob job, Done done) {
  std::shared_ptr<PageReader> reader = std::make_shared<PageReader>(cdp, pages, std::move(job), std::move(done));
  std::weak_ptr<PageReader> weak = reader;
  cdp.After(0, [weak] {
    if (std::shared_ptr<PageReader> self = weak.lock()) self->Begin();
  });
  return reader;
}

void PageReader::Cancel() {
  if (finished_) return;
  finished_ = true;
  done_ = nullptr;
  LetGoAll();
  if (!taken_.empty()) cdp_.FreeTab(taken_);
  taken_.clear();
  ReleaseObjects();
  // What the read still waits for is dropped now, not when the page answers.
  if (read_ != 0) {
    cdp_.Close(read_);
    read_ = 0;
  }
}

void PageReader::Begin() {
  if (finished_) return;
  started_ms_ = cdp_.NowMs();
  // Whatever the call is, it ends: when a step is never answered, this is what ends it.
  int64_t limit = kReadLimitMs;
  if (job_.verb == "wait") limit = (job_.ms >= 0 ? job_.ms + 1000 : job_.timeout_ms + kReadLimitMs);
  if (IsActVerb(job_.verb)) limit = kActLimitMs;
  if (job_.verb == "eval") {
    // Whatever was planned: nothing of a caller's runs in a page of the person's.
    if (!IsIsolatedPlace(job_.profile_dir)) return Fail(EvalNotAllowed());
    limit = kEvalLimitMs;
  }
  // An act whose input was sent is not said to have failed: what became of it is not known, and it is not sent again.
  Later(limit, [this] {
    if (sent_) return Report();
    Fail(MakeError(ErrorCode::kTimeout, job_.verb == "eval" ? kEvalTimedOut : "The page did not answer in time."));
  });
  if (job_.verb == "get.html") return Fail(MakeError(ErrorCode::kUnsupported, "get html is not in this version of Crescent."));
  if (job_.verb == "wait" && job_.load == "networkidle") return Fail(MakeError(ErrorCode::kUnsupported, "wait --load networkidle is not in this version of Crescent."));
  // What is asked of the browser and not of the page, and a pause: nothing is bound.
  if (job_.verb == "get.title" || job_.verb == "get.url") return ReadTitleOrUrl();
  if (job_.verb == "wait" && (job_.ms >= 0 || !job_.url.empty())) return ReadWait();
  Bind([this] {
    if (IsActVerb(job_.verb)) return StartAct();
    if (job_.verb == "snapshot") return ReadSnapshot();
    if (job_.verb == "eval") return ReadEval();
    if (job_.verb == "screenshot") return ReadScreenshot();
    if (job_.verb == "wait") return ReadWait();
    if (job_.verb == "get.count") return ReadCount();
    ReadElement();
  });
}

Error PageReader::MovedError() const {
  if (job_.ref) return UnknownRefError(job_.ref->number);
  return MakeError(ErrorCode::kNavigationFailed, IsActVerb(job_.verb) ? "The page changed before anything was done. Run the command again."
                                                                      : "The page changed while it was read. Run the command again.");
}

void PageReader::Bind(std::function<void()> then) {
  std::optional<PageTabFacts> facts;
  if (!Guard(&facts)) return;
  if (!facts) return Fail(MakeError(ErrorCode::kTabGone, "The tab is gone."));
  main_frame_ = facts->frame;
  read_ = main_frame_.empty() ? 0 : cdp_.Open(job_.profile_dir, job_.live);
  if (read_ == 0) {
    // The page is going to another document, or has none to read: nothing is sent.
    made_objects_ = false;
    return Fail(MovedError());
  }
  then();
}

// Whether the tab still shows the site that was allowed, with the document the call began in. Nothing for a pause, which has no tab. A `wait` for an address is
// for another page by its nature, so it is held to the site alone; every other read, a `wait` too, is held to its document.
std::optional<Error> PageReader::Changed(std::optional<PageTabFacts>* facts) {
  if (job_.live.empty()) return std::nullopt;
  std::optional<PageTabFacts> now = cdp_.PageTab(job_.profile_dir, job_.live);
  if (!now) return MakeError(ErrorCode::kTabGone, "The tab is gone.");
  if (!job_.site.empty() && now->site != job_.site) return SiteChangedError(now->site, IsActVerb(job_.verb));
  const bool by_address = job_.verb == "wait" && !job_.url.empty();
  if (!by_address) {
    if (job_.document_holds && !job_.document_holds()) return MovedError();
    // The browser's own frame of the page changed: another document, even when the session has not heard of it yet.
    if (!main_frame_.empty() && now->frame != main_frame_) return MovedError();
  }
  if (facts) *facts = std::move(now);
  return std::nullopt;
}

bool PageReader::Guard(std::optional<PageTabFacts>* facts) {
  std::optional<Error> error = Changed(facts);
  if (!error) return true;
  // What the page of another site or another document holds is not asked to be let go of: its objects are not this read's to reach.
  made_objects_ = false;
  // After an act's input, the page moving on is what the act did: nothing more is sent, and the reply says where the tab is (FinishRead).
  if (sent_) {
    Report();
    return false;
  }
  Fail(std::move(*error));
  return false;
}

void PageReader::Call(const std::string& method, Json params, std::function<void(CdpReply)> then) {
  if (finished_ || !Guard(nullptr)) return;
  std::weak_ptr<PageReader> weak = weak_from_this();
  cdp_.Send(read_, method, std::move(params), [weak, then = std::move(then)](CdpReply reply) {
    std::shared_ptr<PageReader> self = weak.lock();
    if (!self || self->finished_) return;
    if (reply.too_large) {
      self->Fail(MakeError(ErrorCode::kTooLarge, self->job_.verb == "eval" ? kEvalTooLarge : self->job_.verb == "screenshot" ? kPictureTooLarge : "The page is too large to read."));
      return;
    }
    then(std::move(reply));
  });
}

void PageReader::Later(int64_t ms, std::function<void()> task) {
  std::weak_ptr<PageReader> weak = weak_from_this();
  cdp_.After(ms, [weak, task = std::move(task)] {
    std::shared_ptr<PageReader> self = weak.lock();
    if (!self || self->finished_) return;
    task();
  });
}

bool PageReader::Broken(const CdpReply& reply) {
  if (reply.ok) return false;
  made_objects_ = made_objects_ && !reply.gone && !reply.moved;
  if (sent_ && (reply.gone || reply.moved)) {
    Report();
  } else if (reply.gone) {
    Fail(MakeError(ErrorCode::kTabGone, "The tab is gone."));
  } else if (job_.ref) {
    Fail(MakeError(ErrorCode::kUnknownRef, RefWord(job_.ref->number) + " is no longer in the page. Take a new snapshot with `crescent snapshot`."));
  } else {
    Fail(MakeError(ErrorCode::kNavigationFailed, "The page changed while it was read. Run it again."));
  }
  return true;
}

void PageReader::Fail(Error error) {
  ReadOutcome outcome;
  outcome.error = std::move(error);
  Finish(std::move(outcome));
}

void PageReader::Succeed(Json data) {
  ReadOutcome outcome;
  outcome.data = std::move(data);
  Finish(std::move(outcome));
}

// Every end of a read, a failure as much as an answer, is checked once more: what ends it is said only of the page the read began with. When the tab has gone to
// another site or another document, that is what the call says, and nothing that was read is given.
void PageReader::Finish(ReadOutcome outcome) {
  if (finished_) return;
  // An act that sent its input is past this check: the reply says where the tab went (FinishRead).
  if (std::optional<Error> error = sent_ || evaluated_ ? std::nullopt : Changed(nullptr)) {
    made_objects_ = false;
    outcome = ReadOutcome();
    outcome.error = std::move(error);
  }
  finished_ = true;
  // The caller may drop its hold of this reader from inside its own callback.
  std::shared_ptr<PageReader> self = shared_from_this();
  LetGoAll();
  if (!taken_.empty()) cdp_.FreeTab(taken_);
  taken_.clear();
  ReleaseObjects();
  if (read_ != 0) {
    cdp_.Close(read_);
    read_ = 0;
  }
  Done done = std::move(done_);
  done_ = nullptr;
  if (done) done(std::move(outcome));
}

void PageReader::ReleaseObjects() {
  if (!made_objects_ || read_ == 0) return;
  made_objects_ = false;
  cdp_.Send(read_, "Runtime.releaseObjectGroup", ObjectParams("objectGroup", group_), [](CdpReply) {});
}

void PageReader::World(std::function<void(int64_t)> then) {
  if (world_ >= 0) {
    then(world_);
    return;
  }
  Json params = Json::MakeObject();
  params.Set("frameId", main_frame_);
  params.Set("worldName", kWorldName);
  Call("Page.createIsolatedWorld", std::move(params), [this, then = std::move(then)](CdpReply reply) {
    if (Broken(reply)) return;
    const Json* id = Field(reply.result, "executionContextId");
    if (!id || !id->is_int()) {
      Broken(CdpReply());
      return;
    }
    world_ = id->as_int();
    then(world_);
  });
}

void PageReader::Locate(std::function<void(std::optional<std::string>)> then) {
  if (job_.ref) {
    World([this, then = std::move(then)](int64_t context) {
      Json params = Json::MakeObject();
      params.Set("backendNodeId", job_.ref->backend);
      params.Set("executionContextId", context);
      params.Set("objectGroup", group_);
      made_objects_ = true;
      Call("DOM.resolveNode", std::move(params), [this, then](CdpReply reply) {
        if (Broken(reply)) return;
        const Json* object = Field(reply.result, "object");
        const std::string id = object ? TextField(*object, "objectId") : std::string();
        if (id.empty()) {
          Broken(CdpReply());
          return;
        }
        then(id);
      });
    });
    return;
  }
  World([this, then = std::move(then)](int64_t context) {
    Json arguments = Json::MakeArray();
    arguments.Push(ObjectParams("value", job_.selector.css));
    Json params = Json::MakeObject();
    params.Set("executionContextId", context);
    params.Set("functionDeclaration", std::string(ReadFunctionSource("find_one")));
    params.Set("arguments", std::move(arguments));
    params.Set("returnByValue", false);
    params.Set("objectGroup", group_);
    made_objects_ = true;
    Call("Runtime.callFunctionOn", std::move(params), [this, then](CdpReply reply) {
      if (Broken(reply)) return;
      if (Field(reply.result, "exceptionDetails")) {
        Fail(MakeError(ErrorCode::kBadArgs, "That is not a valid CSS selector."));
        return;
      }
      const Json* result = Field(reply.result, "result");
      const std::string id = result ? TextField(*result, "objectId") : std::string();
      if (id.empty()) {
        then(std::nullopt);
        return;
      }
      then(id);
    });
  });
}

void PageReader::CallOn(const std::string& object, const char* function, Json arguments, std::function<void(const Json&)> then) {
  Json wrapped = Json::MakeArray();
  for (const Json& argument : arguments.items()) wrapped.Push(ObjectParams("value", argument));
  Json params = Json::MakeObject();
  params.Set("objectId", object);
  params.Set("functionDeclaration", std::string(ReadFunctionSource(function)));
  params.Set("arguments", std::move(wrapped));
  params.Set("returnByValue", true);
  Call("Runtime.callFunctionOn", std::move(params), [this, then = std::move(then)](CdpReply reply) {
    if (Broken(reply)) return;
    const Json* result = Field(reply.result, "result");
    const Json* value = result ? Field(*result, "value") : nullptr;
    if (Field(reply.result, "exceptionDetails") || !value) {
      Fail(MakeError(ErrorCode::kInternal, "The page could not be read."));
      return;
    }
    // A node of another document than the page's own: a ref that is none.
    if (BoolField(*value, "stale")) {
      Fail(MovedError());
      return;
    }
    then(*value);
  });
}

void PageReader::CallInWorld(const char* function, Json arguments, std::function<void(const CdpReply&)> then) {
  World([this, function, arguments = std::move(arguments), then = std::move(then)](int64_t context) {
    Json wrapped = Json::MakeArray();
    for (const Json& argument : arguments.items()) wrapped.Push(ObjectParams("value", argument));
    Json params = Json::MakeObject();
    params.Set("executionContextId", context);
    params.Set("functionDeclaration", std::string(ReadFunctionSource(function)));
    params.Set("arguments", std::move(wrapped));
    params.Set("returnByValue", true);
    Call("Runtime.callFunctionOn", std::move(params), [this, then](CdpReply reply) {
      if (Broken(reply)) return;
      then(reply);
    });
  });
}

// ---- eval ----

void PageReader::ReadEval() {
  Json params = Json::MakeObject();
  params.Set("expression", job_.script);
  // The page's own world and nothing beside it: no command-line helpers, and no gesture of a person's.
  params.Set("includeCommandLineAPI", false);
  params.Set("userGesture", false);
  params.Set("awaitPromise", true);
  params.Set("returnByValue", true);
  // Ends a script that never lets go. One that waits is ended by the limit of the call (Begin).
  params.Set("timeout", kEvalLimitMs);
  Call("Runtime.evaluate", std::move(params), [this](CdpReply reply) {
    if (reply.gone) return Fail(MakeError(ErrorCode::kTabGone, "The tab closed before the script ended."));
    if (reply.moved) {
      return Fail(MakeError(ErrorCode::kNavigationFailed, "The tab went to another page before the script ended. What it did until then is not undone."));
    }
    evaluated_ = true;
    const auto threw = [this](const std::string& what) { Fail(MakeError(ErrorCode::kEvalFailed, "The script failed: " + Shortened(what))); };
    if (!reply.ok) {
      if (reply.error.find("terminated") != std::string::npos) return Fail(MakeError(ErrorCode::kTimeout, kEvalTimedOut));
      return threw(reply.error);
    }
    const Json* result = Field(reply.result, "result");
    if (const Json* details = Field(reply.result, "exceptionDetails")) {
      const Json* exception = Field(*details, "exception");
      // What was thrown says it best: an Error's text, else the value itself.
      std::string what = exception ? TextField(*exception, "description") : std::string();
      if (what.empty() && exception) what = TextField(*exception, "value");
      return threw(what.empty() ? TextField(*details, "text") : what);
    }
    Json data = Json::MakeObject();
    const std::string json = TextField(reply.result, "resultJson");
    if (!json.empty()) {
      if (json.size() > kMaxEvalResult) return Fail(MakeError(ErrorCode::kTooLarge, kEvalTooLarge));
      data.Set("resultJson", json);
    } else if (result && TextField(*result, "type") == "undefined") {
      data.Set("resultJson", "null");
    } else {
      const std::string value = result ? TextField(*result, "unserializableValue") : std::string();
      return threw((value.empty() ? std::string("what it gave back") : value) + " cannot be written as JSON. Give back a text of it.");
    }
    Succeed(std::move(data));
  });
}

// ---- screenshot ----

bool PageReader::HoldTab() {
  const std::string tab = job_.profile_dir + "\n" + job_.live;
  if (!cdp_.TakeTab(tab)) {
    Fail(MakeError(ErrorCode::kBusy, "Another command is acting on that tab. Run this one when it has answered."));
    return false;
  }
  taken_ = tab;
  return true;
}

bool PageReader::MayPicture(double* scale) {
  std::optional<PageTabFacts> facts;
  if (!Guard(&facts)) return false;
  if (!facts || !facts->may_capture) {
    Fail(MakeError(ErrorCode::kNotForScripts, "No picture may be taken of this page now: a rule of your organization covers it, or Crescent is taking one."));
    return false;
  }
  if (scale) *scale = facts->device_scale;
  return true;
}

void PageReader::ReadScreenshot() {
  // A picture of the whole page makes its view as large as the page for a moment: no act goes to it then, and no other picture.
  if (!HoldTab()) return;
  double scale = 1;
  if (!MayPicture(&scale)) return;
  Json params = ObjectParams("format", "png");
  if (!job_.full) return TakePicture(std::move(params), false);
  Call("Page.getLayoutMetrics", Json::MakeObject(), [this, scale, params = std::move(params)](CdpReply reply) mutable {
    if (Broken(reply)) return;
    const Json* size = Field(reply.result, "contentSize");
    const Json* width = size ? Field(*size, "width") : nullptr;
    const Json* height = size ? Field(*size, "height") : nullptr;
    const std::optional<PictureArea> area = width && height && width->is_int() && height->is_int() ? PictureAreaFor(width->as_int(), height->as_int(), scale) : std::nullopt;
    if (!area) return Fail(MakeError(ErrorCode::kInternal, "The page has no size to take a picture of."));
    Json clip = Json::MakeObject();
    clip.Set("x", int64_t{0});
    clip.Set("y", int64_t{0});
    clip.Set("width", area->width);
    clip.Set("height", area->height);
    clip.Set("scale", int64_t{1});
    params.Set("captureBeyondViewport", true);
    params.Set("clip", std::move(clip));
    TakePicture(std::move(params), area->cut);
  });
}

void PageReader::TakePicture(Json params, bool cut) {
  Call("Page.captureScreenshot", std::move(params), [this, cut](CdpReply reply) {
    if (reply.gone || reply.moved) {
      Broken(reply);
      return;
    }
    std::string png = reply.ok ? TextField(reply.result, "data") : std::string();
    if (png.empty()) return Fail(MakeError(ErrorCode::kInternal, "The picture could not be taken. Run the command again."));
    // A rule may have come to cover the page meanwhile.
    if (!MayPicture(nullptr)) return;
    Json data = Json::MakeObject();
    data.Set("png", std::move(png));
    if (cut) data.Set("cut", true);
    Succeed(std::move(data));
  });
}

// ---- get, is ----

void PageReader::ReadTitleOrUrl() {
  std::optional<PageTabFacts> facts;
  if (!Guard(&facts)) return;
  if (!facts) {
    Fail(MakeError(ErrorCode::kTabGone, "The tab is gone."));
    return;
  }
  Json data = Json::MakeObject();
  if (job_.verb == "get.title") {
    data.Set("title", facts->title);
  } else {
    data.Set("url", facts->url);
  }
  Succeed(std::move(data));
}

void PageReader::ReadElement() {
  Locate([this](std::optional<std::string> object) {
    if (!object) {
      if (job_.verb == "is.visible") {
        Json data = Json::MakeObject();
        data.Set("visible", false);
        Succeed(std::move(data));
      } else {
        Fail(MakeError(ErrorCode::kNotFound, "No element matches that selector."));
      }
      return;
    }
    const std::string& verb = job_.verb;
    const char* function = nullptr;
    Json arguments = Json::MakeArray();
    if (verb == "get.text") function = "text";
    if (verb == "get.value") function = "value";
    if (verb == "get.attr") {
      function = "attr";
      arguments.Push(job_.name);
    }
    if (verb == "get.box") function = "box";
    if (verb == "is.visible") function = "visible";
    if (verb == "is.enabled") function = "enabled";
    if (verb == "is.checked") function = "checked";
    if (!function) {
      Fail(MakeError(ErrorCode::kInternal, "That is not a read."));
      return;
    }
    CallOn(*object, function, std::move(arguments), [this](const Json& value) {
      Json data = Json::MakeObject();
      const std::string& verb_now = job_.verb;
      if (verb_now == "get.text") {
        data.Set("text", TextField(value, "text"));
        if (BoolField(value, "cut")) data.Set("truncated", true);
      } else if (verb_now == "get.value" || verb_now == "get.attr") {
        if (BoolField(value, "secret")) {
          Fail(MakeError(ErrorCode::kSecretField, "That field holds a secret. Its value is never given."));
          return;
        }
        if (BoolField(value, "refused")) {
          Fail(MakeError(ErrorCode::kUnsupported, "That attribute can hold what a person typed, so a script does not read it."));
          return;
        }
        const Json* item = Field(value, "value");
        data.Set("value", item && item->is_string() ? Json(item->as_string()) : Json());
      } else if (verb_now == "get.box") {
        for (const char* key : {"x", "y", "width", "height"}) {
          const Json* number = Field(value, key);
          data.Set(key, number && number->is_int() ? number->as_int() : int64_t{0});
        }
      } else {
        if (verb_now == "is.checked" && BoolField(value, "none")) {
          Fail(MakeError(ErrorCode::kNotCheckable, "That element is not something that is checked."));
          return;
        }
        const std::string key = verb_now == "is.visible" ? "visible" : verb_now == "is.enabled" ? "enabled" : "checked";
        data.Set(key, BoolField(value, "v"));
      }
      Succeed(std::move(data));
    });
  });
}

void PageReader::ReadCount() {
  if (job_.selector.kind != Selector::Kind::kCss) {
    Fail(MakeError(ErrorCode::kBadArgs, "count takes a CSS selector."));
    return;
  }
  Json arguments = Json::MakeArray();
  arguments.Push(job_.selector.css);
  CallInWorld("count", std::move(arguments), [this](const CdpReply& reply) {
    if (Field(reply.result, "exceptionDetails")) {
      Fail(MakeError(ErrorCode::kBadArgs, "That is not a valid CSS selector."));
      return;
    }
    const Json* result = Field(reply.result, "result");
    const Json* value = result ? Field(*result, "value") : nullptr;
    const Json* number = value ? Field(*value, "n") : nullptr;
    if (!number || !number->is_int()) {
      Fail(MakeError(ErrorCode::kInternal, "The page could not be read."));
      return;
    }
    // A count that stopped is said as "10000+", not as a number it may not be.
    Json data = Json::MakeObject();
    if (BoolField(*value, "more")) {
      data.Set("count", std::to_string(number->as_int()) + "+");
    } else {
      data.Set("count", number->as_int());
    }
    Succeed(std::move(data));
  });
}

// ---- snapshot ----

void PageReader::ReadSnapshot() {
  // The work of the tree is bounded before it is asked for: a page with more elements than a snapshot holds is not read.
  CallInWorld("count_nodes", Json::MakeArray(), [this](const CdpReply& counted) {
    const Json* result = Field(counted.result, "result");
    const Json* value = result ? Field(*result, "value") : nullptr;
    if (!value || !Field(*value, "over")) {
      Fail(MakeError(ErrorCode::kInternal, "The page could not be read."));
      return;
    }
    if (BoolField(*value, "over")) {
      Fail(MakeError(ErrorCode::kTooLarge, "The page is too large to read."));
      return;
    }
    Call("Accessibility.getFullAXTree", Json::MakeObject(), [this](CdpReply reply) {
      if (Broken(reply)) return;
      snapshot_.tree = ParseAxTree(reply.result);
      snapshot_.main_frame = main_frame_;
      FinishSnapshot();
    });
  });
}

void PageReader::FinishSnapshot() {
  ReadOutcome outcome;
  outcome.snapshot = std::move(snapshot_);
  Finish(std::move(outcome));
}

// ---- wait ----

void PageReader::Waited(const char* what) {
  Json data = Json::MakeObject();
  data.Set("waited", what);
  data.Set("ms", cdp_.NowMs() - started_ms_);
  Succeed(std::move(data));
}

void PageReader::TimedOut() {
  std::string what = "The element did not show up.";
  if (!job_.text.empty()) what = "The text did not show up.";
  if (!job_.url.empty()) what = "The tab did not reach that address.";
  if (!job_.load.empty()) what = "The page did not reach that load state.";
  Fail(MakeError(ErrorCode::kTimeout, what + " Waited " + std::to_string(cdp_.NowMs() - started_ms_) + " ms."));
}

void PageReader::ReadWait() {
  if (job_.ms >= 0) {
    Later(job_.ms, [this] { Waited("time"); });
    return;
  }
  deadline_ms_ = started_ms_ + job_.timeout_ms;
  Poll();
}

// One look, then another after a short wait, until what is waited for is there or the time is up.
void PageReader::Poll() {
  if (!Guard(nullptr)) return;
  if (cdp_.NowMs() >= deadline_ms_) {
    TimedOut();
    return;
  }
  const auto again = [this] {
    ReleaseObjects();
    Later(kWaitPollMs, [this] { Poll(); });
  };
  if (!job_.url.empty()) {
    const std::optional<PageTabFacts> facts = cdp_.PageTab(job_.profile_dir, job_.live);
    if (!facts) {
      Fail(MakeError(ErrorCode::kTabGone, "The tab is gone."));
      return;
    }
    if (UrlMatches(job_.url, facts->url)) {
      Waited("url");
      return;
    }
    again();
    return;
  }
  if (!job_.text.empty()) {
    Json arguments = Json::MakeArray();
    arguments.Push(job_.text);
    CallInWorld("body_has_text", std::move(arguments), [this, again](const CdpReply& reply) {
      const Json* result = Field(reply.result, "result");
      const Json* value = result ? Field(*result, "value") : nullptr;
      if (value && value->is_bool() && value->as_bool()) {
        Waited("text");
        return;
      }
      again();
    });
    return;
  }
  if (!job_.load.empty()) {
    CallInWorld("ready_state", Json::MakeArray(), [this, again](const CdpReply& reply) {
      const Json* result = Field(reply.result, "result");
      const Json* value = result ? Field(*result, "value") : nullptr;
      const std::string state = value && value->is_string() ? value->as_string() : std::string();
      const bool ready = job_.load == "load" ? state == "complete" : (state == "interactive" || state == "complete");
      if (ready) {
        Waited(job_.load == "load" ? "load" : "domcontentloaded");
        return;
      }
      again();
    });
    return;
  }
  PollElement();
}

void PageReader::PollElement() {
  Locate([this](std::optional<std::string> object) {
    const auto again = [this] {
      ReleaseObjects();
      Later(kWaitPollMs, [this] { Poll(); });
    };
    if (!object) {
      again();
      return;
    }
    CallOn(*object, "visible", Json::MakeArray(), [this, again](const Json& value) {
      if (BoolField(value, "v")) {
        Waited("element");
        return;
      }
      again();
    });
  });
}

}  // namespace crescent::control
