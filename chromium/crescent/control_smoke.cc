// Copyright 2026 Crescent Authors. MIT License.
// The browser's side of the control channel (crescent/control_service.h), end to end without a window: a real listener on an IO thread, the real files in
// temporary folders, the `crescent` tool's own client (native/core/cli/control_client.h) as the well-behaved caller, and raw sockets as the others. The rules
// themselves are tested by ctest (crescent_control).
//
// Everything is under one folder made in /tmp (a Unix socket's path has to be short); nothing of the person's is looked at.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/functional/function_ref.h"
#include "base/message_loop/message_pump_type.h"
#include "base/posix/eintr_wrapper.h"
#include "base/run_loop.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/test/bind.h"
#include "base/test/simple_test_tick_clock.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/threading/thread.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/config_service.h"
#include "crescent/control_service.h"
#include "crescent/control_socket.h"
#include "crescent/workspace_prefs.h"
#include "native/core/cli/control_client.h"
#include "native/core/config/command_registry.h"
#include "native/core/control/run_dir.h"
#include "native/core/control/server_files.h"

namespace {

namespace cli = crescent::cli;
namespace config = crescent::config;
namespace control = crescent::control;
using control::Json;

int g_checks = 0;
int g_failures = 0;
base::Thread* g_io = nullptr;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

void Settle(base::TimeDelta how_long = base::Milliseconds(200)) {
  base::RunLoop loop;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), how_long);
  loop.Run();
}

// Runs this thread's tasks, which the browser's side needs to answer, until `condition` holds.
bool Until(base::FunctionRef<bool()> condition, base::TimeDelta limit = base::Seconds(20)) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + limit;
  while (!condition()) {
    if (base::TimeTicks::Now() > deadline) return false;
    Settle(base::Milliseconds(5));
  }
  return true;
}

std::string Read(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}

// The permission bits of what is there, links not followed; 0 when nothing is.
unsigned ModeOf(const base::FilePath& path) {
  struct stat info = {};
  return lstat(path.value().c_str(), &info) == 0 ? info.st_mode & 07777 : 0;
}
bool Exists(const base::FilePath& path) {
  struct stat info = {};
  return lstat(path.value().c_str(), &info) == 0;
}
bool IsSocket(const base::FilePath& path) {
  struct stat info = {};
  return lstat(path.value().c_str(), &info) == 0 && S_ISSOCK(info.st_mode);
}

const Json* Member(const Json& object, const char* key) { return object.is_object() ? object.Get(key) : nullptr; }
std::string Text(const Json& object, const char* key) {
  const Json* value = Member(object, key);
  return value && value->is_string() ? value->as_string() : std::string();
}
bool Truth(const Json& object, const char* key) {
  const Json* value = Member(object, key);
  return value && value->is_bool() && value->as_bool();
}
std::string Written(const Json& value) {
  std::string out;
  control::WriteJson(value, &out);
  return out;
}

// Two Profiles: one that is open and in front, one that is not loaded.
class FakeHost : public crescent::ControlHost {
 public:
  std::vector<control::ProfileFacts> Profiles() override { return {{"Default", "Personal", true, true}, {"Profile 1", "Work", false, false}}; }
};

// One data folder, run folder, config folder and switch, as one browser would have them.
struct World {
  World() {
    Check(base::CreateTemporaryDirInDir(base::FilePath("/tmp"), "cc", &root), "a temporary folder");
    data = root.Append("data");
    base::CreateDirectory(data);
#if BUILDFLAG(IS_MAC)
    env.os = config::Os::kMac;
#else
    env.os = config::Os::kLinux;
#endif
    env.darwin_temp_dir = root.value();
    env.vars["XDG_RUNTIME_DIR"] = root.value();
    env.vars["HOME"] = root.value();
    run_dir = base::FilePath(cli::RunDirFor(env));
    crescent::RegisterSetupAndMovePrefs(prefs.registry());  // the browser's own registration, the switch with it

    base::CreateDirectory(root.Append("config"));
    base::CreateDirectory(root.Append("defaults"));
    base::WriteFile(root.Append("defaults").Append("settings.toml"), "# defaults\n");
    crescent::ConfigServiceOptions options;
    options.config_folder = root.Append("config");
    options.defaults_folder = root.Append("defaults");
    config_service = std::make_unique<crescent::ConfigService>(options);
    config_service->Start();
    Check(Until([this] { return config_service->loaded(); }), "the config service loads");
  }
  ~World() {
    service.reset();
    config_service.reset();
    Settle();
    base::DeletePathRecursively(root);
  }

  void Start() {
    crescent::ControlOptions options;
    options.user_data_dir = data;
    options.run_dir = run_dir;
    options.bundle_id = "com.crescentbrowser.macos.dev";
    options.io_runner = g_io->task_runner();
    options.local_state = &prefs;
    options.host = std::make_unique<FakeHost>();
    options.config = config_service->AsWeakPtr();
    options.read_version = base::BindRepeating([] { return std::string("9.9.9-smoke"); });
    options.clock = &clock;
    service = std::make_unique<crescent::ControlService>(std::move(options));
    service->Start();
  }
  void Switch(bool on) { prefs.SetBoolean(crescent::kControlEnabledPref, on); }
  bool Listen() {
    if (!service) Start();
    Switch(true);
    return Until([this] { return service->listening(); });
  }

  base::FilePath Folder() const { return data.Append("Crescent Control"); }
  base::FilePath EndpointFile() const { return Folder().Append("endpoint.json"); }
  base::FilePath LogFile() const { return Folder().Append("script-log.jsonl"); }
  base::FilePath SocketFile() const { return run_dir.Append(base::NumberToString(getpid()) + ".sock"); }
  base::FilePath InstanceFile() const { return run_dir.Append(base::NumberToString(getpid()) + ".json"); }
  control::EndpointResult Endpoint() const { return control::ReadEndpoint(EndpointFile().value(), geteuid()); }
  std::string Token() const { return Endpoint().endpoint.token; }
  size_t LogLines() const {
    const std::string text = Read(LogFile());
    size_t lines = 0;
    for (const char c : text) lines += c == '\n';
    return lines;
  }
  // Every file the running browser publishes is gone.
  bool Removed() const { return !Exists(SocketFile()) && !Exists(InstanceFile()) && !Exists(EndpointFile()); }

  base::FilePath root;
  base::FilePath data;
  base::FilePath run_dir;
  cli::Environment env;
  TestingPrefServiceSimple prefs;
  base::SimpleTestTickClock clock;
  std::unique_ptr<crescent::ConfigService> config_service;
  std::unique_ptr<crescent::ControlService> service;
};

// ---- The tool's own client ----

cli::CallResult CallOnThread(std::string data, cli::Environment env, control::Request request) {
  const cli::Browser browser = cli::FindBrowser(data, env);
  if (!browser.endpoint) {
    cli::CallResult result;
    result.error = browser.error;
    return result;
  }
  return cli::CallBrowser(*browser.endpoint, std::move(request), cli::ControlTimeouts(), {});
}

cli::CallResult Call(World& world, const std::string& verb, const Json& args = Json::MakeObject(), std::optional<std::string> profile = std::nullopt) {
  control::Request request;
  request.id = "1";
  request.verb = verb;
  request.args = args;
  request.profile = std::move(profile);
  cli::CallResult result;
  base::RunLoop loop;
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock()},
                                               base::BindOnce(&CallOnThread, world.data.value(), world.env, std::move(request)),
                                               base::BindLambdaForTesting([&](cli::CallResult answered) {
                                                 result = std::move(answered);
                                                 loop.Quit();
                                               }));
  loop.Run();
  return result;
}
std::string Code(const cli::CallResult& result) { return result.error ? result.error->code : std::string(); }

// ---- A caller that does as it likes ----

class Raw {
 public:
  explicit Raw(const base::FilePath& socket) {
    int error = 0;
    fd_.reset(control::ConnectUnix(socket.value(), &error));
  }
  bool connected() const { return fd_.is_valid(); }

  // False when the other end no longer takes it.
  bool Write(std::string_view text) {
    while (!text.empty()) {
      const ssize_t length = HANDLE_EINTR(send(fd_.get(), text.data(), text.size(), 0));
      if (length > 0) {
        text.remove_prefix(static_cast<size_t>(length));
      } else if (length < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        Drain();
        Settle(base::Milliseconds(2));
      } else {
        return false;
      }
    }
    return true;
  }
  void EndWriting() { shutdown(fd_.get(), SHUT_WR); }

  // The next line; nothing when the connection closed, or nothing came in time.
  std::optional<std::string> Line(base::TimeDelta limit = base::Seconds(10)) {
    Until(
        [this] {
          Drain();
          return closed_ || buffer_.find('\n') != std::string::npos;
        },
        limit);
    const size_t end = buffer_.find('\n');
    if (end == std::string::npos) return std::nullopt;
    std::string line = buffer_.substr(0, end);
    buffer_.erase(0, end + 1);
    return line;
  }
  std::optional<control::Reply> Reply() {
    const std::optional<std::string> line = Line();
    if (!line) return std::nullopt;
    control::Parsed<control::ServerLine> parsed = control::ParseServerLine(*line);
    if (!parsed) return std::nullopt;
    return std::move(parsed.value->reply);
  }
  // Whether the browser closed it, having sent nothing more.
  bool Closed(base::TimeDelta limit = base::Seconds(10)) {
    return Until(
               [this] {
                 Drain();
                 return closed_;
               },
               limit) &&
           buffer_.empty();
  }
  bool Open() {
    Drain();
    return !closed_;
  }

  bool Hello(const std::string& token) {
    control::Hello hello;
    hello.token = token;
    hello.client_name = "smoke";
    hello.client_version = "1";
    std::string line;
    control::Serialize(hello, &line);
    return Write(line + "\n");
  }
  // Says hello and takes the answer: the connection's id, or "".
  std::string Greet(const std::string& token) {
    if (!Hello(token)) return std::string();
    const std::optional<control::Reply> reply = Reply();
    return reply && reply->ok ? Text(reply->data, "connection") : std::string();
  }

 private:
  void Drain() {
    std::array<char, 4096> chunk{};
    while (!closed_ && fd_.is_valid()) {
      const ssize_t length = HANDLE_EINTR(read(fd_.get(), chunk.data(), chunk.size()));
      if (length > 0) {
        buffer_.append(base::as_string_view(base::span(chunk).first(static_cast<size_t>(length))));
      } else {
        if (length == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) closed_ = true;
        return;
      }
    }
  }

  base::ScopedFD fd_;
  std::string buffer_;
  bool closed_ = false;
};

std::string RequestLine(const std::string& id, const std::string& verb) { return "{\"v\":1,\"id\":\"" + id + "\",\"verb\":\"" + verb + "\"}\n"; }

// The descriptors of this process that are a Unix socket bound to `path`: how many, and how many of them a child would not get.
void Listeners(const std::string& path, int* found, int* closed_on_exec) {
  *found = 0;
  *closed_on_exec = 0;
  DIR* const directory = opendir("/dev/fd");
  if (!directory) return;
  while (const dirent* entry = readdir(directory)) {
    const std::string name(entry->d_name);
    int fd = -1;
    if (!base::StringToInt(name, &fd) || fd == dirfd(directory)) continue;
    sockaddr_un address = {};
    socklen_t length = sizeof(address);
    if (getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) != 0 || address.sun_family != AF_UNIX) continue;
    const std::string_view whole = base::as_string_view(base::span(address.sun_path));
    if (whole.substr(0, whole.find('\0')) != path) continue;
    ++*found;
    if (fcntl(fd, F_GETFD) & FD_CLOEXEC) ++*closed_on_exec;
  }
  closedir(directory);
}

// ---- The tests ----

void TheSwitchAndTheFiles() {
  World world;
  Check(!world.prefs.GetBoolean(crescent::kControlEnabledPref), "the switch is off by default");
  world.Start();
  Settle();
  Check(!world.service->listening() && !Exists(world.run_dir) && !Exists(world.Folder()), "the switch is off: no socket and no files");

  Check(world.Listen(), "turned on while running, it listens");
  Check(ModeOf(world.run_dir) == 0700 && ModeOf(world.Folder()) == 0700, "both folders are 0700");
  Check(IsSocket(world.SocketFile()) && ModeOf(world.SocketFile()) == 0600, "the socket is 0600");
  Check(ModeOf(world.InstanceFile()) == 0600 && ModeOf(world.EndpointFile()) == 0600, "the files are 0600");
  const control::EndpointResult found = world.Endpoint();
  Check(found.outcome == control::EndpointOutcome::kFound, "the tool accepts the endpoint: " + found.why);
  Check(found.endpoint.pid == getpid() && found.endpoint.socket == world.SocketFile().value() && found.endpoint.browser == "9.9.9-smoke", "what it says");
  Check(found.endpoint.token.size() == 43 && found.endpoint.token.find_first_of("+/=") == std::string::npos, "32 bytes of token, base64url");
  Check(found.endpoint.started_at.size() == 20 && found.endpoint.started_at.back() == 'Z', "when it started");
  const control::Instances running = control::ListInstances(world.run_dir.value(), geteuid());
  Check(running.alive.size() == 1 && running.alive[0].user_data_dir == world.data.value() && running.alive[0].channel == "dev" &&
            running.alive[0].bundle_id == "com.crescentbrowser.macos.dev",
        "`crescent instances` finds it");
  Check(Read(world.InstanceFile()).find(found.endpoint.token) == std::string::npos, "the run folder's file has no token");
  Settle();
  int listeners = 0, closed_on_exec = 0;
  Listeners(world.SocketFile().value(), &listeners, &closed_on_exec);
  Check(listeners >= 1 && closed_on_exec == listeners, "the listening socket is closed in child processes");

  world.Switch(false);
  Check(Until([&] { return world.Removed(); }), "turned off, its files are removed");
  Check(!world.service->listening(), "and it does not listen");
  Check(!Raw(world.SocketFile()).connected(), "nothing accepts");

  Check(world.Listen(), "on again");
  Check(world.Token() != found.endpoint.token && !world.Token().empty(), "with a new token");
  world.Switch(false);
  world.Switch(true);
  world.Switch(false);
  world.Switch(true);
  Check(Until([&] { return world.service->listening() && world.Endpoint().outcome == control::EndpointOutcome::kFound; }), "after quick changes it listens");
  Check(Call(world, "status").error == std::nullopt, "and answers");

  world.service.reset();  // the browser quits
  Check(Until([&] { return world.Removed(); }), "quitting removes its files");
  Check(Exists(world.LogFile()), "the script log stays");
}

void HappyPath() {
  World world;
  Check(world.Listen(), "listening");

  const cli::CallResult status = Call(world, "status");
  Check(!status.error, "status: " + Code(status));
  Check(status.hello.browser == "9.9.9-smoke" && status.hello.protocol.min == 1 && status.hello.protocol.max == 1, "the hello's answer");
  Check(!status.hello.connection.empty() && status.hello.connection.size() <= 128, "a connection id");
  Check(status.hello.profiles.size() == 2 && status.hello.profiles[0].dir == "Default" && status.hello.profiles[0].active, "the Profiles");
  Check(Text(status.data, "browser") == "9.9.9-smoke" && Member(status.data, "protocol") && Member(status.data, "profiles"), "status's data: " + Written(status.data));

  const cli::CallResult commands = Call(world, "commands.list");
  const Json* list = Member(commands.data, "commands");
  Check(!commands.error && list && list->is_array() && list->items().size() == config::Commands().size(), "commands list has every command");
  if (list && list->is_array() && !list->items().empty()) {
    const Json& first = list->items()[0];
    Check(!Text(first, "id").empty() && !Text(first, "name").empty() && !Text(first, "class").empty(), "with its id, name and class");
  }

  base::WriteFile(world.root.Append("config").Append("settings.toml"), "[appearance]\ntab_size = \"compact\"\n");
  const cli::CallResult good = Call(world, "config.reload");
  Check(!good.error && Truth(good.data, "ok"), "config reload: " + Written(good.data));
  Check(Written(good.data).find("\"name\":\"settings.toml\",\"state\":\"ok\"") != std::string::npos, "it says what it read");
  base::WriteFile(world.root.Append("config").Append("settings.toml"), "[appearance\n");
  const cli::CallResult bad = Call(world, "config.reload");
  Check(!bad.error && !Truth(bad.data, "ok") && Written(bad.data).find("line 1") != std::string::npos, "and what is wrong: " + Written(bad.data));

  // A connection id is the connection's own.
  Raw one(world.SocketFile()), two(world.SocketFile());
  const std::string first = one.Greet(world.Token());
  const std::string second = two.Greet(world.Token());
  Check(!first.empty() && !second.empty() && first != second, "each connection has its own id");

  // Two requests in one write: one at a time, in order.
  Check(one.Write(RequestLine("a", "status") + RequestLine("b", "commands.list")), "two requests");
  const std::optional<control::Reply> a = one.Reply();
  const std::optional<control::Reply> b = one.Reply();
  Check(a && a->ok && a->id == "a" && b && b->ok && b->id == "b", "two replies, in order");
}

void Refusals() {
  World world;
  Check(world.Listen(), "listening");

  const cli::CallResult closes = Call(world, "tabs.close", [] {
    Json ids = Json::MakeArray();
    ids.Push(Json("t1"));
    Json args = Json::MakeObject();
    args.Set("ids", std::move(ids));
    return args;
  }());
  Check(Code(closes) == "grant_required" && closes.error->grant == "tabs.close" && closes.error->prompt == "blocked", "a verb that needs a grant: " + Code(closes));
  const cli::CallResult later = Call(world, "tabs.list");
  Check(Code(later) == "unsupported" && later.error->message.find("PR 4.4") != std::string::npos, "a verb that comes later: " + Code(later));
  Check(Code(Call(world, "no.such")) == "unknown_verb", "an unknown verb");
  Json extra = Json::MakeObject();
  extra.Set("extra", true);
  Check(Code(Call(world, "status", extra)) == "bad_args", "bad args");
  Check(Code(Call(world, "status", Json::MakeObject(), "Work")) == "profile_not_open", "a Profile that is not loaded");
  Check(Code(Call(world, "status", Json::MakeObject(), "Nobody")) == "not_found", "a Profile that is not there");
  Check(!Call(world, "status", Json::MakeObject(), "Personal").error, "a Profile by name");

  Raw caller(world.SocketFile());
  Check(!caller.Greet(world.Token()).empty(), "hello");
  Check(caller.Write("not json\n"), "a line that is not JSON");
  std::optional<control::Reply> reply = caller.Reply();
  Check(reply && !reply->ok && reply->error.code == "bad_request", "is refused");
  Check(caller.Write("{\"v\":1,\"id\":\"9\",\"verb\":5}\n"), "a request of the wrong shape");
  reply = caller.Reply();
  Check(reply && !reply->ok && reply->id == "9" && reply->error.code == "bad_request", "the refusal carries its id");
  Check(caller.Write(RequestLine("10", "status")), "and the connection goes on");
  reply = caller.Reply();
  Check(reply && reply->ok && reply->id == "10", "answered");

  Raw long_line(world.SocketFile());
  Check(!long_line.Greet(world.Token()).empty(), "hello");
  long_line.Write(std::string(control::kMaxRequestLine + 1, 'a'));
  reply = long_line.Reply();
  Check(reply && !reply->ok && reply->error.code == "too_large", "a line over 1 MiB");
  Check(long_line.Closed(), "and the connection closes");

  const size_t before = world.LogLines();
  Raw cut(world.SocketFile());
  Check(!cut.Greet(world.Token()).empty(), "hello");
  cut.Write("{\"v\":1,\"id\":\"1\",\"verb\":\"config.reload\"}");
  cut.EndWriting();
  Check(cut.Closed(), "a line without its newline gets no reply");
  Settle();
  Check(world.LogLines() == before, "and is never acted on");
  Raw cut_hello(world.SocketFile());
  cut_hello.Write("{\"v\":1,\"hello\":{\"token\":\"" + world.Token() + "\"}}");
  cut_hello.EndWriting();
  Check(cut_hello.Closed(), "nor is a hello without one");

  Raw newer(world.SocketFile());
  newer.Write("{\"v\":2,\"hello\":{\"token\":\"x\"}}\n");
  reply = newer.Reply();
  Check(reply && !reply->ok && reply->error.code == "version_mismatch", "another version");
  Check(newer.Closed(), "then closed");
  Raw no_hello(world.SocketFile());
  no_hello.Write(RequestLine("1", "status"));
  reply = no_hello.Reply();
  Check(reply && !reply->ok, "a request before the hello is refused");
  Check(no_hello.Closed(), "and nothing runs");
}

void WrongTokens() {
  World world;
  Check(world.Listen(), "listening");
  const std::string token = world.Token();

  Raw waiting(world.SocketFile());  // has said nothing yet
  Raw greeted(world.SocketFile());
  Check(!greeted.Greet(token).empty(), "hello");

  const auto wrong = [&world] {
    Raw caller(world.SocketFile());
    caller.Hello("wrong");
    Check(caller.Closed(), "a wrong token is closed without a word");
  };
  wrong();
  Check(!Call(world, "status").error, "one wrong token closes nothing else");
  // The right token just now started the count again.
  for (int i = 0; i < 4; ++i) wrong();
  // Connections that close without a hello, as `crescent instances` makes, do not count.
  for (int i = 0; i < 10; ++i) Check(Raw(world.SocketFile()).connected(), "a connection that says nothing");
  Settle();
  Check(Raw(world.SocketFile()).connected(), "four wrong tokens: still listening");
  Check(waiting.Open(), "the connection that waits is still there");
  wrong();
  base::RunLoop closed;
  world.service->CheckLockoutForTesting(closed.QuitClosure());
  closed.Run();
  Check(!Raw(world.SocketFile()).connected(), "the fifth closes the listener");
  Check(waiting.Closed(), "and what had not said hello");
  Check(greeted.Write(RequestLine("1", "status")), "a connection that had");
  const std::optional<control::Reply> reply = greeted.Reply();
  Check(reply && reply->ok, "goes on");

  const auto look = [&world] {
    base::RunLoop loop;
    world.service->CheckLockoutForTesting(loop.QuitClosure());
    loop.Run();
  };
  world.clock.Advance(base::Milliseconds(control::kWrongTokenClosedMs - 1));
  look();
  Check(!Raw(world.SocketFile()).connected(), "closed until 30 seconds are over");
  world.clock.Advance(base::Milliseconds(1));
  look();
  Check(Raw(world.SocketFile()).connected(), "then it listens again");
  Settle();
  Check(!Call(world, "status").error, "and answers, with the same token");
  Check(world.Token() == token, "the files did not change");
  int listeners = 0, closed_on_exec = 0;
  Listeners(world.SocketFile().value(), &listeners, &closed_on_exec);
  Check(listeners >= 1 && closed_on_exec == listeners, "the new listening socket is closed in child processes too");
}

void EightConnections() {
  World world;
  Check(world.Listen(), "listening");
  std::vector<std::unique_ptr<Raw>> open;
  for (int i = 0; i < 8; ++i) open.push_back(std::make_unique<Raw>(world.SocketFile()));
  Raw ninth(world.SocketFile());
  Check(ninth.Closed(base::Seconds(5)), "the ninth is closed at once");
  for (const std::unique_ptr<Raw>& one : open) Check(one->Open(), "the eight stay");
  open.pop_back();
  Settle();
  Raw again(world.SocketFile());
  Check(!again.Greet(world.Token()).empty(), "a place that is free is used again");
}

void WhoMayConnect() {
  net::UnixDomainServerSocket::Credentials peer = {};
  peer.user_id = geteuid();
  Check(crescent::ControlPeerAllowed(geteuid(), peer), "the browser's own user");
  peer.user_id = geteuid() + 1;
  Check(!crescent::ControlPeerAllowed(geteuid(), peer), "another user");
  peer.user_id = 0;
  Check(geteuid() == 0 || !crescent::ControlPeerAllowed(geteuid(), peer), "not the administrator either");
}

void UnsafeFolders() {
  {
    World world;
    const base::FilePath elsewhere = world.root.Append("elsewhere");
    base::CreateDirectory(elsewhere);
    chmod(elsewhere.value().c_str(), 0700);
    Check(symlink(elsewhere.value().c_str(), world.run_dir.value().c_str()) == 0, "a link for the run folder");
    world.Start();
    world.Switch(true);
    Settle(base::Seconds(1));
    Check(!world.service->listening(), "a run folder that is a link is refused");
    Check(base::IsDirectoryEmpty(elsewhere) && !Exists(world.EndpointFile()), "and nothing is written through it");
    unlink(world.run_dir.value().c_str());
    world.Switch(false);
    Check(world.Listen(), "with the link gone, off and on again listens");
  }
  {
    World world;
    const base::FilePath elsewhere = world.root.Append("elsewhere");
    base::CreateDirectory(elsewhere);
    chmod(elsewhere.value().c_str(), 0700);
    Check(symlink(elsewhere.value().c_str(), world.Folder().value().c_str()) == 0, "a link for the control folder");
    world.Start();
    world.Switch(true);
    Settle(base::Seconds(1));
    Check(!world.service->listening() && base::IsDirectoryEmpty(elsewhere), "a control folder that is a link is refused");
    Check(!Exists(world.SocketFile()), "and no socket is made");
  }
  {
    World world;
    world.data = world.root.Append(std::string(150, 'd'));
    base::CreateDirectory(world.data);
    Check(world.Listen(), "a data folder longer than a socket's path can be: the socket is not in it");
    Check(!Call(world, "status").error, "and the tool reaches it");
  }
}

void LeftBehind() {
  const auto left = [](World& world, long pid) {
    base::CreateDirectory(world.Folder());
    chmod(world.Folder().value().c_str(), 0700);
    const control::Endpoint endpoint{1, pid, "/tmp/nowhere/" + base::NumberToString(pid) + ".sock", "old", {1, 1}, "0.1.0", "2026-01-01T00:00:00Z"};
    base::WriteFile(world.EndpointFile(), control::SerializeEndpoint(endpoint));
    chmod(world.EndpointFile().value().c_str(), 0600);
  };
  {
    World world;
    const pid_t child = fork();
    if (child == 0) _exit(0);
    int status = 0;
    waitpid(child, &status, 0);
    left(world, child);
    Check(world.Listen(), "an endpoint.json of a process that is gone is no obstacle");
    Check(world.Endpoint().endpoint.pid == getpid(), "and is replaced");
  }
  {
    World world;
    left(world, getppid());
    const std::string before = Read(world.EndpointFile());
    world.Start();
    world.Switch(true);
    Settle(base::Seconds(1));
    Check(!world.service->listening() && !Exists(world.SocketFile()) && !Exists(world.InstanceFile()), "that of a live process stops the listener");
    Check(Read(world.EndpointFile()) == before, "and is left as it was");
    world.service.reset();
    Settle();
    Check(Read(world.EndpointFile()) == before, "at quit too");
  }
}

void TheLog() {
  World world;
  Check(world.Listen(), "listening");
  Check(world.LogLines() == 0, "a hello alone, or none, writes nothing");
  Check(!Call(world, "status").error, "one");
  Check(world.LogLines() == 1, "one line, written before the reply");
  Call(world, "tabs.list");
  Call(world, "no.such");
  Check(world.LogLines() == 3, "a line for each request, a refused one too");
  Raw caller(world.SocketFile());
  const std::string connection = caller.Greet(world.Token());
  caller.Write("not json\n");
  Check(caller.Reply().has_value() && world.LogLines() == 4, "and for a line that is no request");
  const std::string log = Read(world.LogFile());
  Check(!connection.empty() && log.find(connection) == std::string::npos, "no connection id in the log");
  Check(log.find(world.Token()) == std::string::npos, "no token in the log");
  Check(log.find("\"actor\":\"script:cli\"") != std::string::npos && log.find("\"client\":\"crescent 0.2.0\"") != std::string::npos &&
            log.find("\"pid\":" + base::NumberToString(getpid())) != std::string::npos,
        "who asked: " + log);
  Check(log.find("\"verb\":\"status\",\"profile\":\"Default\"") != std::string::npos && log.find("\"verdict\":\"ok\"") != std::string::npos, "what was asked");
  Check(log.find("\"code\":\"unsupported\"") != std::string::npos && log.find("\"verb\":\"unknown\"") != std::string::npos, "and what was refused");
  Check(ModeOf(world.LogFile()) == 0600, "the log is 0600");

  // Three files of 1 MiB.
  std::string full = "{\"seq\":100,\"pad\":\"";
  full += std::string(control::kMaxLogFile - 30 - full.size(), 'x') + "\"}\n";
  base::WriteFile(world.LogFile(), full);
  Check(!Call(world, "status").error, "a request with a full log");
  Check(Read(world.Folder().Append("script-log.1.jsonl")) == full, "the full file is kept aside");
  Check(world.LogLines() == 1, "and a new one begun");

  // A log that cannot be written stops no reply.
  base::DeleteFile(world.LogFile());
  Check(symlink("/dev/null", world.LogFile().value().c_str()) == 0, "a link for the log");
  Check(!Call(world, "status").error && !Call(world, "status").error, "the requests are still answered");
}

}  // namespace

int main(int argc, char** argv) {
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(240));
    fprintf(stderr, "FAIL the smoke did not finish in 240 seconds (a hang)\n");
    fflush(stderr);
    _exit(3);
  }).detach();
  signal(SIGPIPE, SIG_IGN);  // a caller of this smoke writes to connections the browser closed
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
  base::Thread io("control_smoke_io");
  Check(io.StartWithOptions(base::Thread::Options(base::MessagePumpType::IO, 0)), "the IO thread");
  g_io = &io;

  WhoMayConnect();
  TheSwitchAndTheFiles();
  HappyPath();
  Refusals();
  WrongTokens();
  EightConnections();
  UnsafeFolders();
  LeftBehind();
  TheLog();

  io.Stop();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
