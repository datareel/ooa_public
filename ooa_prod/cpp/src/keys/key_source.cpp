// ----------------------------------------------------------- //
// C++ Source File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 12/10/2026
// Date Last Modified: 12/10/2026
// Copyright (c) 2001-2026 DataReel Software Development
// ----------------------------------------------------------- //
/*
This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version, with the additional terms in the
NOTICE file.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program. If not, see <https://www.gnu.org/licenses/>.

NOT FINANCIAL ADVICE: for data analysis only; see NOTICE.
*/
// SPDX-License-Identifier: GPL-3.0-or-later
// Where OOA's keys come from (key_source.h)
// ----------------------------------------------------------- //
#include "key_source.h"

#include <cctype>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>

#include "keystore.h"
#include "sysutil.h"
#include "unlock.h"

namespace fs = std::filesystem;

namespace ooa {
namespace keys {

namespace {
struct Source {
  std::mutex mu;
  bool tried = false, prompt = false;
  std::string open_error;
  std::unique_ptr<KeyStore> ks;
  std::map<std::string, std::string> values;   // env name -> value ("" = not in the store)
  std::map<std::string, std::string> given;    // set_key: values given to the running process
};

Source &source() {
  static Source s;
  return s;
}

std::string trim_right(std::string s) {
  while(!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
  return s;
}

// Open the store once (the caller holds the lock): false and s.open_error when it cannot be opened
bool open_store(Source &s) {
  if(s.tried) return s.ks != nullptr;
  s.tried = true;
  const std::string db = default_keys_db();
  std::error_code ec;
  if(!fs::exists(db, ec)) {
    s.open_error = "no keys database at " + db + " (make one with: ooa keys init)";
    return false;
  }
  const std::string folder = fs::path(db).parent_path().string();
  Auth auth;
  std::string kf = sys::env("OOA_KEYS_KEY_FILE");
  if(!sys::env("OOA_KEYS_PASSWORD_FILE").empty()) {
    // owner 12/10/2026: no password in a plain file (a KMS, vault or command unlock keeps none on disk)
    s.open_error = "OOA_KEYS_PASSWORD_FILE is not supported: no password file (OOA keeps no password in a plain file; "
                   "use a KMS / vault / command unlock, a key file, RSA or a smart card)";
    return false;
  }
  if(!kf.empty()) {
    auth.method = Auth::Method::KeyFile;
    auth.file = kf;
  } else if(sys::env("OOA_KEYS_RSA") == "1") {
    auth.method = Auth::Method::Rsa;
    auth.rsa_passphrase_file = sys::env("OOA_KEYS_RSA_PASSPHRASE_FILE");
  } else if(sys::env("OOA_KEYS_SMARTCARD") == "1") {
    std::string pin;
    if(!s.prompt || !sys::read_hidden("smart card PIN: ", pin) || pin.empty()) {
      s.open_error = "OOA_KEYS_SMARTCARD=1 needs a person at a terminal for the PIN";
      return false;
    }
    auth.method = Auth::Method::SmartCard;
    auth.smartcard_slot = sys::env("OOA_KEYS_SMARTCARD_SLOT");
    auth.smartcard_cert_id = sys::env("OOA_KEYS_SMARTCARD_CERT_ID");
    auth.smartcard_provider = sys::env("OOA_KEYS_SMARTCARD_PROVIDER");
    auth.password = pin;
    sys::wipe(pin);
  } else {
    UnlockConfig c;
    std::string err;
    if(load_unlock_config(folder, c, err)) {
      std::string pw;
      if(!unlock_fetch(c, folder, pw, err)) {
        s.open_error = c.provider + " unlock: " + err;
        return false;
      }
      auth.password = pw;
      sys::wipe(pw);
    } else if(!err.empty()) {
      s.open_error = err;
      return false;
    } else {
      std::string pw;
      if(!s.prompt || !sys::read_hidden("OOA keys database password: ", pw) || pw.empty()) {
        s.open_error = "the keys database " + db + " is locked: no unlock method (OOA_KEYS_KEY_FILE, "
                       "OOA_KEYS_RSA=1, `ooa keys kms setup`, or a person at a terminal)";
        return false;
      }
      auth.password = pw;
      sys::wipe(pw);
    }
  }
  s.ks.reset(new KeyStore(db, auth));
  auth.wipe();
  if(!s.ks->tool_found()) {
    s.open_error = "epdb_auth_tool not found (" + s.ks->tool() + "): install EPDB";
    s.ks.reset();
    return false;
  }
  return true;
}
}  // namespace

bool is_live_key_name(const std::string &env_name) {
  std::string u;
  for(char ch : env_name) u += static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
  for(const char *w : {"LIVE", "TRADE", "TRADING", "SCHWAB", "TRADESTATION", "WEBULL", "BROKER"})
    if(u.find(w) != std::string::npos) return true;
  return false;
}

std::string default_keys_db() {
  std::string e = sys::env("OOA_KEYS_DB");
  if(!e.empty()) return e;
  return sys::path_join(sys::path_join(sys::path_join(sys::home_dir(), ".config/ooa"), "keys"), "ooa_keys.ehd");
}

bool record_for(const std::string &env_name, std::string &record, std::string &field) {
  record.clear();
  field = "password";
  if(env_name == "APCA_API_KEY_ID") {
    record = "alpaca";
    field = "username";
    return true;
  }
  if(env_name == "APCA_API_SECRET_KEY") {
    record = "alpaca";
    return true;
  }
  std::string r;
  for(char ch : env_name) r += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  for(const char *end : {"_api_key", "_key", "_token"}) {
    std::string e = end;
    if(r.size() > e.size() && r.compare(r.size() - e.size(), e.size(), e) == 0) {
      r.erase(r.size() - e.size());
      break;
    }
  }
  if(!valid_name(r)) return false;
  record = r;
  return true;
}

namespace {
std::string lookup(const std::string &env_name, std::string *why);
}

std::string secret(const std::string &env_name, std::string *why) {
  if(env_name.empty()) {
    if(why) *why = "no key variable named";
    return "";
  }
  if(is_live_key_name(env_name)) {
    if(why) *why = env_name + " names a live trading key: OOA never accepts one (virtual trading only)";
    return "";
  }
  return lookup(env_name, why);
}

std::string live_key(const std::string &env_name, std::string *why) {
  if(env_name.empty()) {
    if(why) *why = "no key variable named";
    return "";
  }
  return lookup(env_name, why);
}

namespace {
std::string lookup(const std::string &env_name, std::string *why) {
  {
    Source &g = source();
    std::lock_guard<std::mutex> lock(g.mu);
    auto it = g.given.find(env_name);
    if(it != g.given.end()) return it->second;
  }
  std::string k = trim_right(sys::env(env_name.c_str()));
  if(!k.empty()) return k;
  std::string record, field;
  if(!record_for(env_name, record, field)) {
    if(why) *why = "no key: " + env_name + " is not set";
    return "";
  }
  Source &s = source();
  std::lock_guard<std::mutex> lock(s.mu);
  auto it = s.values.find(env_name);
  if(it == s.values.end()) {
    std::string v;
    if(open_store(s)) {
      Result r = s.ks->get(record, field, v);
      if(!r.ok) {
        sys::wipe(v);
        if(r.code != 3) {   // 3: no such record (a key the person did not store); anything else is worth saying
          if(why) *why = "no key: " + env_name + " is not set, and the keys database: " + r.error;
          return "";
        }
      }
    }
    it = s.values.emplace(env_name, trim_right(v)).first;
    sys::wipe(v);
  }
  if(it->second.empty() && why) {
    *why = "no key: " + env_name + " is not set (keys come only from the environment or OOA's encrypted keys database: " +
           (s.ks ? "no " + record + " " + field + " there; ooa keys set " + record : s.open_error) + ")";
  }
  return it->second;
}
}  // namespace

void set_key(const std::string &env_name, const std::string &value) {
  Source &s = source();
  std::lock_guard<std::mutex> lock(s.mu);
  auto it = s.given.find(env_name);
  if(it != s.given.end()) {
    sys::wipe(it->second);
    s.given.erase(it);
  }
  if(!value.empty()) s.given[env_name] = value;
}

std::string read_again(const std::string &env_name, std::string *why) {
  if(env_name.empty() || is_live_key_name(env_name)) {
    if(why) *why = env_name.empty() ? "no key variable named" : env_name + " names a live trading key: OOA never accepts one (virtual trading only)";
    return "";
  }
  const std::string prog = sys::env("OOA_KEYS_REFRESH");
  if(!prog.empty()) {
    sys::ProgramResult p = sys::run_program({prog, env_name}, "", 60);
    std::string v = p.started && !p.timed_out && p.exit_code == 0 ? trim_right(p.out) : "";
    sys::wipe(p.out);
    if(v.empty() && why)
      *why = "no key: " + env_name + (!p.started ? ": the refresh program did not start" : p.timed_out ? ": the refresh program took too long"
                                      : " was not found by the refresh program (exit " + std::to_string(p.exit_code) + ")");
    return v;
  }
  {   // the store again, not what was read before
    Source &s = source();
    std::lock_guard<std::mutex> lock(s.mu);
    for(auto &kv : s.values) sys::wipe(kv.second);
    s.values.clear();
    s.ks.reset();
    s.tried = false;
    s.open_error.clear();
    std::string record, field, v;
    if(record_for(env_name, record, field) && open_store(s)) {
      Result r = s.ks->get(record, field, v);
      v = r.ok ? trim_right(v) : "";
      if(!v.empty()) return v;
    }
  }
  std::string v = trim_right(sys::env(env_name.c_str()));
  if(v.empty() && why) *why = "no key: " + env_name + " is neither in OOA's keys database nor in the environment";
  return v;
}

bool save_key(const std::string &env_name, const std::string &value, std::string *why) {
  std::string record, field;
  if(value.empty() || !record_for(env_name, record, field)) {
    if(why) *why = "no store record for " + env_name;
    return false;
  }
  Source &s = source();
  std::lock_guard<std::mutex> lock(s.mu);
  if(!s.ks) {
    if(why) *why = "the keys database is not open in this process (" + (s.open_error.empty() ? std::string("nothing read from it yet") : s.open_error) + ")";
    return false;
  }
  Result r = s.ks->set(record, {{field, value}});
  if(!r.ok) {
    if(why) *why = "the keys database: " + r.error;
    return false;
  }
  auto it = s.values.find(env_name);
  if(it != s.values.end()) sys::wipe(it->second);
  s.values[env_name] = value;
  return true;
}

void allow_password_prompt(bool allow) {
  Source &s = source();
  std::lock_guard<std::mutex> lock(s.mu);
  s.prompt = allow;
}

void reset_key_source() {
  Source &s = source();
  std::lock_guard<std::mutex> lock(s.mu);
  for(auto &kv : s.values) sys::wipe(kv.second);
  s.values.clear();
  for(auto &kv : s.given) sys::wipe(kv.second);
  s.given.clear();
  s.ks.reset();
  s.tried = false;
  s.open_error.clear();
}

}  // namespace keys
}  // namespace ooa
