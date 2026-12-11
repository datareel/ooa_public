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
// `ooa keys` (keys_cmd.h)
// ----------------------------------------------------------- //
#include "keys_cmd.h"

#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "key_source.h"
#include "keystore.h"
#include "nlohmann/json.hpp"
#include "sysutil.h"
#include "unlock.h"

namespace ooa {

namespace {

struct Args {
  std::vector<std::string> pos;
  std::map<std::string, std::string> opt;
  bool has(const std::string &k) const { return opt.count(k) > 0; }
  std::string get(const std::string &k, const std::string &d = "") const {
    auto it = opt.find(k);
    return it == opt.end() ? d : it->second;
  }
};

int fail(const std::string &why) {
  std::cerr << "ooa: " << why << "\n";
  return 1;
}

bool confirmed(const Args &a, const std::string &question) {
  if(a.has("yes")) return true;
  if(!sys::stdin_is_terminal()) {
    std::cerr << "ooa: not confirmed (no terminal: add --yes)\n";
    return false;
  }
  std::cout << question << " [y/N] " << std::flush;
  std::string ans;
  std::getline(std::cin, ans);
  return ans == "y" || ans == "Y" || ans == "yes";
}

std::string join(const std::vector<std::string> &v, const char *sep) {
  std::string o;
  for(const auto &x : v) o += (o.empty() ? "" : sep) + x;
  return o;
}

// The keys database's path: --keys-db, else $OOA_KEYS_DB, else ~/.config/ooa/keys/ooa_keys.ehd
std::string keys_db_path(const Args &a) { return a.has("keys-db") ? a.get("keys-db") : keys::default_keys_db(); }

// One line of standard input with no terminal (a script's password or fields)
bool stdin_line(std::string &line) {
  if(!std::getline(std::cin, line)) return false;
  if(!line.empty() && line.back() == '\r') line.pop_back();
  return true;
}

// A smart card (--smartcard: the PIN asked with no echo, or the first line of standard input), an unlock command
// (--unlock-command "PROGRAM ARGS": its first line of output is the password), or the saved KMS / vault settings
// (<keys folder>/ooa_keys_unlock.json, `ooa keys kms setup`; only when use_saved and not --no-kms). 1 = auth is set,
// 0 = none of these (ask for the password), -1 = an error (err says why; never a value)
int external_unlock(const Args &a, keys::Auth &auth, bool use_saved, const std::string &keys_folder, std::string &err) {
  if(a.has("smartcard")) {
    auth.method = keys::Auth::Method::SmartCard;
    auth.smartcard_slot = a.get("smartcard-slot");
    auth.smartcard_cert_id = a.get("smartcard-cert-id");
    auth.smartcard_provider = a.get("smartcard-provider");
    std::string pin;
    bool got = sys::stdin_is_terminal() ? sys::read_hidden("smart card PIN: ", pin) : stdin_line(pin);
    if(!got || pin.empty()) {
      err = "no smart card PIN (with no terminal the PIN is the first line of standard input)";
      return -1;
    }
    auth.password = pin;
    sys::wipe(pin);
    return 1;
  }
  keys::UnlockConfig c;
  bool have = false;
  if(a.has("unlock-command")) {
    c.provider = "command";
    c.command = keys::split_command(a.get("unlock-command"));
    have = true;
  } else if(use_saved && !a.has("no-kms")) {
    have = keys::load_unlock_config(keys_folder, c, err);
    if(!err.empty()) return -1;
  }
  if(!have) return 0;
  std::string pw;
  if(!keys::unlock_fetch(c, keys_folder, pw, err)) {
    err = c.provider + " unlock: " + err + (a.has("unlock-command") ? "" : " (--no-kms asks for the password instead)");
    return -1;
  }
  auth.method = keys::Auth::Method::Password;
  auth.password = pw;
  sys::wipe(pw);
  return 1;
}

int cmd_keys_kms(const Args &a, keys::KeyStore &ks, const std::string &db, std::string &typed);
int cmd_keys_records(const Args &a, const std::string &what, keys::KeyStore &ks);

int cmd_keys(const Args &a) {
  const std::string what = a.pos.empty() ? "list" : a.pos[0];
  const std::string db = keys_db_path(a);
  if(what == "path") {
    std::cout << db << "\n";
    return 0;
  }
  if(what == "exec") return fail("keys exec [--vars A,B] [--stdin] -- PROGRAM ARGS");
  if(what == "source") {   // where each key comes from: the environment or the keys database (never a value)
    if(a.has("keys-db")) ::setenv("OOA_KEYS_DB", db.c_str(), 1);
    std::vector<std::string> names(a.pos.begin() + 1, a.pos.end());
    if(names.empty()) names = {"APCA_API_KEY_ID", "APCA_API_SECRET_KEY", "ANTHROPIC_API_KEY"};
    keys::allow_password_prompt(true);
    int missing = 0;
    for(const std::string &n : names) {
      const bool in_env = !sys::env(n.c_str()).empty();
      std::string why, record, field;
      std::string v = keys::secret(n, &why);
      if(v.empty()) {
        std::cout << n << "  missing: " << why << "\n";
        missing++;
      } else if(in_env) {
        std::cout << n << "  set (the environment)\n";
      } else {
        keys::record_for(n, record, field);
        std::cout << n << "  set (the keys database: " << record << " " << field << ")\n";
      }
      sys::wipe(v);
    }
    return missing ? 3 : 0;
  }
  keys::Auth auth;
  int methods = 0;
  if(a.has("key-file")) {
    auth.method = keys::Auth::Method::KeyFile;
    auth.file = a.get("key-file");
    methods++;
  }
  if(a.has("password-file"))   // owner 12/10/2026: no password in a plain file
    return fail("--password-file is not supported: no password file (OOA keeps no password in a plain file; use "
                "ooa keys kms setup, --key-file, --rsa-key or --smartcard)");
  if(a.has("rsa-key")) {
    auth.method = keys::Auth::Method::Rsa;
    auth.rsa_passphrase_file = a.get("rsa-passphrase-file");
    methods++;
  }
  if(a.has("smartcard")) methods++;
  if(a.has("unlock-command")) methods++;
  if(methods > 1)
    return fail("give one of --key-file, --rsa-key, --smartcard, --unlock-command (or none: the password)");
  const std::string kms_sub = what == "kms" ? (a.pos.size() > 1 ? a.pos[1] : "status") : "";
  const std::string keys_folder = std::filesystem::u8path(db).parent_path().u8string();
  if(what == "kms" && (kms_sub == "status" || kms_sub == "remove" || kms_sub == "providers")) {
    keys::KeyStore none(db, keys::Auth{}, a.get("epdb-auth-tool"));
    std::string empty;
    return cmd_keys_kms(a, none, db, empty);
  }
  keys::KeyStore ks(db, auth, a.get("epdb-auth-tool"));
  if(!ks.tool_found()) return fail("epdb_auth_tool not found (" + ks.tool() + "): install EPDB, or give --epdb-auth-tool PATH");
  const bool tty = sys::stdin_is_terminal();
  const bool exists = std::filesystem::exists(std::filesystem::u8path(db));
  const bool creating = what == "init";
  if(!creating && !exists) return fail("no keys database at " + db + " (make one with: ooa keys init)");
  // A smart card, an unlock command or the saved KMS / vault settings first (not for a new database, and not for
  // kms setup, which stores the password the person types)
  bool external = false;
  std::string typed;   // kms setup: the typed password, wiped at the end
  if(creating && (a.has("smartcard") || a.has("unlock-command")))
    return fail("a new keys database is made with a password or --key-file; add a smart card after: ooa keys smartcard add");
  if(!creating && !(what == "kms" && kms_sub == "setup")) {
    std::string err;
    int x = external_unlock(a, auth, methods == 0, keys_folder, err);
    if(x < 0) return fail(err);
    if(x > 0) {
      ks = keys::KeyStore(db, auth, a.get("epdb-auth-tool"));
      auth.wipe();
      external = true;
    }
  }
  // The password: asked with no echo at a terminal, else the first line of standard input
  if(!external && auth.method == keys::Auth::Method::Password) {
    std::string pw;
    if(tty) {
      if(!sys::read_hidden(creating ? "the new keys database's password: " : "keys database password: ", pw))
        return fail("no password");
      if(creating) {
        std::string again;
        sys::read_hidden("the same password again: ", again);
        bool same = again == pw;
        sys::wipe(again);
        if(!same) {
          sys::wipe(pw);
          return fail("the passwords differ: nothing made");
        }
      }
    } else if(!stdin_line(pw)) {
      return fail("no password (with no terminal the password is the first line of standard input)");
    }
    if(creating && pw.size() < 8) {
      sys::wipe(pw);
      return fail("the password must be at least 8 characters (EPDB's rule)");
    }
    if(pw.empty()) return fail("an empty password");
    auth.password = pw;
    if(what == "kms") typed = pw;
    sys::wipe(pw);
    ks = keys::KeyStore(db, auth, a.get("epdb-auth-tool"));
    auth.wipe();
  }
  auto bad = [&](const keys::Result &r) { return fail(r.error + (r.code == 2 ? " (the database stays locked)" : "")); };

  if(what == "kms") {
    int rc = cmd_keys_kms(a, ks, db, typed);
    sys::wipe(typed);
    return rc;
  }
  if(what == "smartcard") {   // smartcard add: the card in the reader gets access to the database
    if(a.pos.size() < 2 || a.pos[1] != "add")
      return fail("keys smartcard add [--smartcard-cert-id ID] [--smartcard-slot N] [--smartcard-provider MODULE]");
    keys::Result r = ks.add_smartcard(a.get("smartcard-cert-id"), a.get("smartcard-slot"), a.get("smartcard-provider"));
    if(!r.ok) return bad(r);
    std::cout << "the smart card has access to " << db << " (unlock with: ooa keys --smartcard list)\n";
    return 0;
  }
  if(what == "init") {
    keys::Result r = ks.create();
    if(!r.ok) return bad(r);
    std::cout << "made the keys database " << db
              << (auth.method == keys::Auth::Method::KeyFile ? " (unlocked by the key file " + auth.file + ")" : "") << "\n";
    return 0;
  }
  return cmd_keys_records(a, what, ks);
}

// kms: the keys database's password from a KMS, a vault or a command (unlock.h). setup stores the password the person
// typed (checked against the database first), reads it back and compares, then saves the settings.
int cmd_keys_kms(const Args &a, keys::KeyStore &ks, const std::string &db, std::string &typed) {
  const std::string sub = a.pos.size() > 1 ? a.pos[1] : "status";
  const std::string folder = std::filesystem::u8path(db).parent_path().u8string();
  const std::string cfg_path = keys::unlock_config_path(folder);
  if(sub == "providers") {
    for(const auto &p : keys::unlock_providers()) std::printf("  %-8s %s\n", p.first.c_str(), p.second.c_str());
    return 0;
  }
  keys::UnlockConfig c;
  std::string err;
  const bool have = keys::load_unlock_config(folder, c, err);
  if(sub == "status") {
    if(!err.empty()) return fail(err);
    if(!have) {
      std::cout << "no KMS or vault unlock: the keys database asks for its password (the default; EPDB needs no other "
                   "service). Set one up with: ooa keys kms setup --provider aws|gcp|azure|vault|command ...\n";
      return 0;
    }
    const std::string tool = keys::unlock_tool(c);
    std::cout << "settings:  " << cfg_path << "\nprovider:  " << c.provider << "\n";
    if(!c.key.empty()) std::cout << "key:       " << c.key << "\n";
    if(!c.region.empty()) std::cout << "region:    " << c.region << "\n";
    if(!c.profile.empty()) std::cout << "profile:   " << c.profile << "\n";
    if(!c.vault_name.empty()) std::cout << "vault:     " << c.vault_name << ", secret " << c.secret << "\n";
    if(!c.path.empty()) std::cout << "path:      " << c.path << ", field " << (c.field.empty() ? "password" : c.field) << "\n";
    if(!c.command.empty()) std::cout << "command:   " << join(c.command, " ") << "\n";
    std::cout << "tool:      " << tool << (sys::find_program(tool).empty() ? " (NOT FOUND)" : " (found)") << "\n";
    return 0;
  }
  if(sub == "remove") {
    if(!have) return fail(err.empty() ? "no KMS or vault unlock to remove" : err);
    if(!confirmed(a, "remove the " + c.provider + " unlock settings (" + cfg_path + ")?")) return 3;
    std::error_code ec;
    std::filesystem::remove(std::filesystem::u8path(cfg_path), ec);
    if(ec) return fail("cannot remove " + cfg_path);
    std::cout << "removed " << cfg_path << ": the keys database asks for its password again";
    if(c.provider == "azure" || c.provider == "vault")
      std::cout << " (the password is still in the " << c.provider << " secret: remove it there if you want)";
    std::cout << "\n";
    return 0;
  }
  if(sub == "test") {   // cmd_keys opened ks through the saved settings
    if(!have) return fail(err.empty() ? "no KMS or vault unlock set up (ooa keys kms setup)" : err);
    std::vector<std::string> names;
    keys::Result r = ks.list(names);
    if(!r.ok) return fail(r.error);
    std::cout << c.provider << " unlocked " << db << " (" << names.size() << " keys)\n";
    return 0;
  }
  if(sub != "setup")
    return fail("keys kms setup|status|test|remove|providers (setup: --provider aws|gcp|azure|vault|command ...)");
  if(typed.empty()) return fail("kms setup stores the database password: type it (not a key file, RSA key or smart card)");
  keys::UnlockConfig n;
  n.provider = a.get("provider");
  n.key = a.has("key-id") ? a.get("key-id") : a.get("key");
  n.region = a.get("region");
  n.profile = a.get("profile");
  n.vault_name = a.get("vault");
  n.secret = a.get("secret");
  n.path = a.get("kv-path");
  n.field = a.get("field");
  n.tool = a.get("tool");
  if(a.has("unlock-command")) n.command = keys::split_command(a.get("unlock-command"));
  if(!keys::check_unlock_config(n, err)) return fail(err);
  if(sys::find_program(keys::unlock_tool(n)).empty())
    return fail(keys::unlock_tool(n) + " not found: install it and sign in first (or give --tool PATH)");
  // the typed password must open the database before it is stored anywhere
  std::vector<std::string> names;
  keys::Result r = ks.list(names);
  if(!r.ok) return fail(r.error + " (nothing stored)");
  if(!keys::unlock_store(n, folder, typed, err)) return fail(n.provider + ": " + err + " (nothing saved)");
  std::string back;
  if(!keys::unlock_fetch(n, folder, back, err)) return fail(n.provider + " stored it but reading it back failed: " + err + " (nothing saved)");
  bool same = back == typed;
  sys::wipe(back);
  if(!same)
    return fail(n.provider + (n.provider == "command" ? "'s output is not the database password" : " gave back another value") +
                " (nothing saved)");
  if(!keys::save_unlock_config(folder, n, err)) return fail(err);
  std::cout << "the keys database's password now comes from " << n.provider << " (" << cfg_path << ")\n"
            << "ooa keys and every command that reads a key unlock through it; --no-kms asks for the password instead\n";
  return 0;
}

// list, info, set, rm, check on an open keys database
int cmd_keys_records(const Args &a, const std::string &what, keys::KeyStore &ks) {
  const std::string db = ks.db();
  const bool tty = sys::stdin_is_terminal();
  auto bad = [&](const keys::Result &r) { return fail(r.error + (r.code == 2 ? " (the database stays locked)" : "")); };
  if(what == "list") {
    std::vector<std::string> names;
    keys::Result r = ks.list(names);
    if(!r.ok) return bad(r);
    if(names.empty()) std::cout << "no keys in " << db << "\n";
    for(const std::string &n : names) std::cout << n << "\n";
    return 0;
  }
  if(what == "info") {
    std::string json;
    keys::Result r = ks.info(json);
    if(!r.ok) return bad(r);
    auto j = nlohmann::json::parse(json, nullptr, false);
    if(j.is_discarded()) return fail("epdb_auth_tool --db-info gave no JSON");
    std::cout << db << ": EPDB format " << j.value("format", 0) << ", " << j.value("records", 0) << " keys, "
              << (j.contains("users") && j["users"].is_array() ? j["users"].size() : 0) << " RSA / smart card users, key generation "
              << j.value("key_generation", 0) << "\n";
    return 0;
  }
  if(what == "set") {
    if(a.pos.size() != 2) return fail("keys set NAME [--fields username,password,...]");
    const std::string name = a.pos[1];
    if(!keys::valid_name(name)) return fail("a key name is 1 to 64 letters, digits, '_', '-', '.' or '/'");
    std::vector<std::pair<std::string, std::string>> fields;
    auto clear_fields = [&]() {
      for(auto &f : fields) sys::wipe(f.second);
    };
    if(tty) {
      // asked one at a time, no echo; an empty answer leaves the field as it is
      std::string list = a.get("fields", "username,password");
      std::stringstream ls(list);
      std::string f;
      while(std::getline(ls, f, ',')) {
        if(std::find(keys::field_names().begin(), keys::field_names().end(), f) == keys::field_names().end()) {
          clear_fields();
          return fail("no field " + f);
        }
        std::string label = f == "username" ? "API key id (username)" : f == "password" ? "API secret (password)" : f;
        std::string v;
        if(!sys::read_hidden(name + " " + label + ": ", v)) {
          clear_fields();
          return fail("no input");
        }
        if(!v.empty()) fields.emplace_back(f, v);
        sys::wipe(v);
      }
    } else {
      // field=value lines on standard input (after the password line when the password unlocks)
      std::string line;
      while(stdin_line(line)) {
        if(line.empty() || line[0] == '#') continue;
        auto eq = line.find('=');
        if(eq == std::string::npos) {
          sys::wipe(line);
          clear_fields();
          return fail("standard input: expected field=value lines (the value is never shown)");
        }
        fields.emplace_back(line.substr(0, eq), line.substr(eq + 1));
        sys::wipe(line);
      }
    }
    if(fields.empty()) return fail("no fields given: nothing changed");
    std::string names;
    for(const auto &f : fields) names += (names.empty() ? "" : ", ") + f.first;
    keys::Result r = ks.set(name, fields);
    clear_fields();
    if(!r.ok) return bad(r);
    std::cout << "saved " << name << " (" << names << ")\n";
    return 0;
  }
  if(what == "rm") {
    if(a.pos.size() != 2) return fail("keys rm NAME");
    if(!confirmed(a, "remove the key " + a.pos[1] + " from " + db + "?")) return 3;
    keys::Result r = ks.remove(a.pos[1]);
    if(!r.ok) return bad(r);
    std::cout << "removed " << a.pos[1] << "\n";
    return 0;
  }
  if(what == "check") {
    // Which keys are there and which of their fields hold a value (the values stay in memory and are wiped)
    std::vector<std::string> names;
    keys::Result r = ks.list(names);
    if(!r.ok) return bad(r);
    std::vector<std::string> want(a.pos.begin() + 1, a.pos.end());
    if(want.empty()) want = names;
    int missing = 0;
    for(const std::string &n : want) {
      if(std::find(names.begin(), names.end(), n) == names.end()) {
        std::cout << n << "  missing\n";
        missing++;
        continue;
      }
      std::string line = n + " ";
      for(const char *f : {"username", "password"}) {
        std::string v;
        keys::Result g = ks.get(n, f, v);
        line += std::string(" ") + f + (g.ok && !v.empty() ? " set" : " empty");
        sys::wipe(v);
      }
      std::cout << line << "\n";
    }
    return missing ? 3 : 0;
  }
  return fail("keys init|list|set NAME|rm NAME|check [NAME...]|info|path|source [VAR...]|exec [--vars A,B] [--stdin] -- CMD|kms ...|smartcard add "
              "[--keys-db FILE] [--key-file FILE | --rsa-key [--rsa-passphrase-file FILE] | "
              "--smartcard [--smartcard-slot N] [--smartcard-cert-id ID] [--smartcard-provider MODULE] | "
              "--unlock-command \"PROGRAM ARGS\"] [--no-kms]");
}

}  // namespace

// keys exec [--vars A,B] [--stdin] -- PROGRAM ARGS: PROGRAM with the named keys (from the environment or the keys
// database, as the engine reads them; never printed). Default vars: the Alpaca pair.
// --stdin (review 12/10 item 16): the keys go to PROGRAM's standard input as one JSON line {"keys": {NAME: VALUE}},
// then end of input, and never into its environment, which any process of the same user can read in
// /proc/PID/environ and which every child inherits (automate/ooa_standalone_feeds.py loop --keys-stdin).
// Without --stdin they go into PROGRAM's environment, for a program that can read them no other way.
int keys_exec(const Args &a, char **cmd) {
  if(!cmd || !cmd[0]) return fail("keys exec [--vars A,B] [--stdin] -- PROGRAM ARGS");
  if(a.has("keys-db")) ::setenv("OOA_KEYS_DB", a.get("keys-db").c_str(), 1);
  keys::allow_password_prompt(true);
  const bool on_stdin = a.has("stdin");
  std::string list = a.get("vars", "APCA_API_KEY_ID,APCA_API_SECRET_KEY");
  std::stringstream ls(list);
  std::string n;
  nlohmann::json j = nlohmann::json::object();
  while(std::getline(ls, n, ',')) {
    if(n.empty()) continue;
    std::string why;
    std::string v = keys::secret(n, &why);
    if(v.empty()) {
      std::cerr << "ooa keys exec: " << why << "\n";
      continue;
    }
    if(on_stdin) {
      j[n] = v;
      ::unsetenv(n.c_str());     // a key this process had in its environment is not handed on there either
    } else {
      ::setenv(n.c_str(), v.c_str(), 1);
    }
    sys::wipe(v);
  }
  if(on_stdin) {
    std::string line = nlohmann::json{{"keys", j}}.dump() + "\n";
    for(auto &kv : j.items()) {
      std::string &s = kv.value().get_ref<std::string &>();
      sys::wipe(s);
    }
    int fds[2];
    // the line fits a pipe's buffer (64 KiB), so it is written whole before PROGRAM starts; no process stays behind
    if(line.size() > 60000 || ::pipe2(fds, O_CLOEXEC) != 0) {
      sys::wipe(line);
      return fail("keys exec --stdin: cannot make the pipe");
    }
    std::size_t off = 0;
    while(off < line.size()) {
      ssize_t w = ::write(fds[1], line.data() + off, line.size() - off);
      if(w < 0 && errno == EINTR) continue;
      if(w <= 0) break;
      off += static_cast<std::size_t>(w);
    }
    const bool whole = off == line.size();
    sys::wipe(line);
    ::close(fds[1]);
    if(!whole || ::dup2(fds[0], 0) < 0) return fail("keys exec --stdin: cannot hand the keys over");
    ::close(fds[0]);
  }
  ::execvp(cmd[0], cmd);
  return fail(std::string("keys exec: cannot run ") + cmd[0]);
}

int keys_command(int argc, char **argv) {
  // argv[1] is "keys". The flags that take no value never take the next word (ooa keys --smartcard list).
  static const std::set<std::string> no_value = {"smartcard", "rsa-key", "no-kms", "yes", "stdin"};
  Args a;
  for(int i = 2; i < argc; i++) {
    if(std::string(argv[i]) == "--") {   // keys exec: the program and its arguments follow
      if(a.pos.empty() || a.pos[0] != "exec") return fail("'--' is only for: ooa keys exec [--vars A,B] [--stdin] -- PROGRAM ARGS");
      return keys_exec(a, argv + i + 1);
    }
    std::string s = argv[i];
    if(s.rfind("--", 0) == 0 && s.size() > 2) {
      std::string k = s.substr(2), v = "1";
      auto eq = k.find('=');
      if(eq != std::string::npos) {
        v = k.substr(eq + 1);
        k = k.substr(0, eq);
      } else if(!no_value.count(k) && i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) {
        v = argv[++i];
      }
      a.opt[k] = v;
    } else {
      a.pos.push_back(s);
    }
  }
  return cmd_keys(a);
}

}  // namespace ooa
