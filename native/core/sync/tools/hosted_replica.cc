// Copyright 2026 Crescent Authors. MIT License.
// Hosted desktop replicas driven over stdin and stdout, for the interop test against the real sync Worker
// (packages/cloud/worker/native-interop.test.mjs). One JSON value per line. A command is {"client","do",...}; each request a replica makes is written as
// {"http":{method,target,headers,body}} and answered by one line {status,headers,body}; the command ends with {"result":...}. State lives in memory.
#include <chrono>
#include <cstdio>
#include <iostream>
#include <map>
#include <memory>
#include <string>

#include "native/core/sync/desktop_replica.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/store.h"

using namespace crescent::sync;

namespace {

std::string Field(const Json& value, const char* key) {
  const Json* field = value.Get(key);
  return field && field->is_string() ? field->as_string() : std::string();
}

void Write(const Json& value) {
  std::cout << CanonicalJson(value) << std::endl;
}

bool Read(Json* value) {
  std::string line;
  if (!std::getline(std::cin, line)) return false;
  *value = ParseJson(line);
  return true;
}

HttpResponse Ask(const HttpRequest& request) {
  Json headers = Json::MakeObject();
  for (const auto& [name, value] : request.headers) headers.Set(name, value);
  Json call = Json::MakeObject();
  call.Set("method", request.method);
  call.Set("target", request.target);
  call.Set("headers", std::move(headers));
  call.Set("body", request.body);
  Json line = Json::MakeObject();
  line.Set("http", std::move(call));
  Write(line);
  Json answer;
  if (!Read(&answer)) return {.status = 0, .headers = {}, .body = {}};
  HttpResponse response{.status = static_cast<int>(answer.Get("status")->as_int()), .headers = {}, .body = Field(answer, "body")};
  if (const std::string signature = Field(answer, "signature"); !signature.empty())
    response.headers["Crescent-Hub-Signature"] = signature;
  return response;
}

struct Client {
  MemoryStore disk;
  std::unique_ptr<DesktopReplica> replica;
  std::optional<HostedWatchRequest> watch;
};

}  // namespace

int main() {
  providers::OpenSslCrypto provider;
  const Crypto crypto(provider.table());
  std::map<std::string, std::unique_ptr<Client>> clients;
  const auto now = [] {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  };
  Json command;
  while (Read(&command)) {
    const std::string name = Field(command, "client"), action = Field(command, "do");
    auto& client = clients[name];
    const auto open = [&] {
      client->replica = std::make_unique<DesktopReplica>(DesktopReplica::Config{.crypto = provider.table(), .store = client->disk.table(),
          .transport = {}, .now = now, .hosted_transport = Ask, .hosted_realm = "production"});
      return client->replica->Open();
    };
    Json result = Json::MakeObject();
    if (!client) {
      client = std::make_unique<Client>();
      open();
    }
    DesktopReplica& replica = *client->replica;
    if (action == "hosted") {
      result = replica.Hosted(Field(command, "action"), *command.Get("args"));
    } else if (action == "sync") {
      result = replica.Sync();
    } else if (action == "pull") {
      result = replica.SyncPull();
    } else if (action == "call") {
      result = ParseJson(replica.CallText(Field(command, "action"), Field(command, "args")));
    } else if (action == "status") {
      result = replica.Status();
    } else if (action == "link") {
      result = replica.LinkProfile(Field(command, "local"), Field(command, "profile"));
    } else if (action == "reopen") {
      result = open();
    } else if (action == "watch") {
      client->watch = replica.PrepareHostedWatch();
      result.Set("ok", client->watch.has_value());
      if (client->watch) {
        Json headers = Json::MakeObject();
        for (const auto& [key, value] : client->watch->request.headers) headers.Set(key, value);
        result.Set("target", client->watch->request.target);
        result.Set("headers", std::move(headers));
      }
    } else if (action == "upgrade") {
      result.Set("ok", client->watch && client->watch->VerifyUpgrade(crypto, 101, Field(command, "signature")));
    } else {
      result.Set("ok", false);
      result.Set("error", "UNKNOWN_ACTION");
    }
    Json line = Json::MakeObject();
    line.Set("result", std::move(result));
    Write(line);
  }
  return 0;
}
