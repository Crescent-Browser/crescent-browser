// Copyright 2026 Crescent Authors. MIT License.
// The sandboxed half of login_import.h: reading "Login Data" files. Only the
// import parser (and its tests) link this file; it never sees a key.
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "base/containers/span.h"
#include "crescent/login_import.h"
#include "sql/initialization.h"
#include "third_party/sqlite/sqlite3.h"

namespace crescent {
namespace {

std::string Text(sqlite3_stmt* statement, int index) {
  const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(statement, index));
  const int bytes = sqlite3_column_bytes(statement, index);
  if (!text || bytes <= 0 || static_cast<size_t>(bytes) > kMaxLoginFieldBytes) return std::string();
  return std::string(text, static_cast<size_t>(bytes));
}

std::string Blob(sqlite3_stmt* statement, int index) {
  const auto* blob = static_cast<const char*>(sqlite3_column_blob(statement, index));
  const int bytes = sqlite3_column_bytes(statement, index);
  if (!blob || bytes <= 0 || static_cast<size_t>(bytes) > kMaxEncryptedPasswordBytes) return std::string();
  return std::string(blob, static_cast<size_t>(bytes));
}

// The columns every Chromium "logins" table has had since 2013, then the
// newer ones when present.
constexpr char kCurrentQuery[] =
    "SELECT origin_url, action_url, username_element, username_value, password_element, password_value, "
    "signon_realm, scheme, blacklisted_by_user, date_created, times_used, federation_url, date_last_used, "
    "date_password_modified FROM logins";
constexpr char kOlderQuery[] =
    "SELECT origin_url, action_url, username_element, username_value, password_element, password_value, "
    "signon_realm, scheme, blacklisted_by_user, date_created, times_used, '' FROM logins";

void ReadOne(base::span<const uint8_t> database, std::vector<ImportedLogin>& out) {
  if (database.empty() || database.size() > kMaxLoginDatabaseBytes) return;
  // SQLite reads the image in place; it must outlive the connection.
  std::vector<uint8_t> image(database.begin(), database.end());
  sql::EnsureSqliteInitialized(/*create_wrapper=*/false);
  sqlite3* db = nullptr;
  if (sqlite3_open_v2(":memory:", &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_MEMORY, nullptr) != SQLITE_OK) {
    if (db) sqlite3_close(db);
    return;
  }
  sqlite3_stmt* statement = nullptr;
  bool current = true;
  if (sqlite3_deserialize(db, "main", image.data(), static_cast<sqlite3_int64>(image.size()),
                          static_cast<sqlite3_int64>(image.size()), SQLITE_DESERIALIZE_READONLY) == SQLITE_OK) {
    if (sqlite3_prepare_v2(db, kCurrentQuery, -1, &statement, nullptr) != SQLITE_OK) {
      sqlite3_finalize(statement);
      statement = nullptr;
      current = false;
      sqlite3_prepare_v2(db, kOlderQuery, -1, &statement, nullptr);
    }
  }
  while (statement && out.size() < kMaxImportedLogins && sqlite3_step(statement) == SQLITE_ROW) {
    // A sign-in through another site (federated) has no password.
    if (!Text(statement, 11).empty()) continue;
    ImportedLogin login;
    login.scheme = sqlite3_column_int(statement, 7);
    login.blocked_by_user = sqlite3_column_int(statement, 8) != 0;
    login.signon_realm = Text(statement, 6);
    login.url = Text(statement, 0);
    login.action = Text(statement, 1);
    login.username_element = Text(statement, 2);
    login.username_value = Text(statement, 3);
    login.password_element = Text(statement, 4);
    login.encrypted_password = Blob(statement, 5);
    if (!KeepImportedLogin(login)) continue;
    login.date_created = sqlite3_column_int64(statement, 9);
    login.times_used = sqlite3_column_int(statement, 10);
    if (current) {
      login.date_last_used = sqlite3_column_int64(statement, 12);
      login.date_password_modified = sqlite3_column_int64(statement, 13);
    }
    out.push_back(std::move(login));
  }
  sqlite3_finalize(statement);
  sqlite3_close(db);
}

}  // namespace

std::vector<ImportedLogin> ReadLoginDatabases(const std::vector<base::span<const uint8_t>>& databases) {
  std::vector<ImportedLogin> all;
  for (const auto& database : databases) ReadOne(database, all);
  // One entry per login, as Chromium identifies them; the most recently
  // changed copy wins.
  using Key = std::tuple<std::string, std::string, std::string, std::string, std::string>;
  std::map<Key, size_t> seen;
  std::vector<ImportedLogin> out;
  for (auto& login : all) {
    Key key{login.signon_realm, login.url, login.username_element, login.username_value, login.password_element};
    // When its password last changed; older databases only know creation.
    const auto changed = [](const ImportedLogin& l) {
      return l.date_password_modified > 0 ? l.date_password_modified : l.date_created;
    };
    if (const auto it = seen.find(key); it != seen.end()) {
      if (changed(login) > changed(out[it->second])) out[it->second] = std::move(login);
      continue;
    }
    seen.emplace(std::move(key), out.size());
    out.push_back(std::move(login));
  }
  return out;
}

}  // namespace crescent
