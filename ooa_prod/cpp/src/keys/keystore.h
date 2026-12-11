// ----------------------------------------------------------- //
// C++ Header File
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
// OOA's encrypted key store (`ooa keys`, the default): the Alpaca market data keys and the AI model keys in an
// Encrypted Password Database (EPDB) file, opened only through EPDB's epdb_auth_tool. No key is ever kept in a plain
// text file.
//
//   database   --keys-db FILE, else $OOA_KEYS_DB, else ~/.config/ooa/keys/ooa_keys.ehd (the folder mode 700); never
//              inside $OOA_DATA (the data folder is copied to standby nodes)
//   unlock     password (asked on the terminal with no echo; with no terminal the first line of standard input),
//              --key-file FILE (an EPDB symmetric key file), --rsa-key (the user's EPDB
//              RSA key; --rsa-passphrase-file FILE when it has a passphrase), or --smartcard (a PKCS#11 smart card
//              or token EPDB knows; the PIN asked like the password and sent on standard input). The password may
//              also come from a KMS or vault, or any command (unlock.h): it is then held like a typed password.
//   records    one record a key (key_source.h names them): alpaca (username = the API key id, password = the
//              secret), anthropic, gemini, ... (password = the key); account-information, website-link, notes
//
// Secrets travel only on epdb_auth_tool's standard input (the password on its first line, the record's fields
// after it), never in its arguments; OOA never prints, logs or writes a field value. get() hands a value to the
// caller in memory only; the caller wipes it (sys::wipe) when done.
// ----------------------------------------------------------- //
#ifndef OOA_KEYS_KEYSTORE_H
#define OOA_KEYS_KEYSTORE_H

#include <string>
#include <vector>

namespace ooa {
namespace keys {

struct Auth {
  enum class Method { Password, KeyFile, Rsa, SmartCard } method = Method::Password;
  std::string file;          // the key file
  std::string rsa_passphrase_file;
  std::string smartcard_slot, smartcard_cert_id, smartcard_provider;   // SmartCard: optional, as epdb_auth_tool's
  std::string password;      // Method::Password: held in memory only (wipe() clears it); SmartCard: the PIN
  void wipe();
};

struct Result {
  bool ok = false;
  int code = 0;              // epdb_auth_tool's exit code: 2 the credential did not open the database, 3 not found,
                             // 4 locked by another writer, 7 read or write error; -1 the tool could not be run
  std::string error;         // why (never a field value)
};

// The fields a record may hold (the EPDB field names)
const std::vector<std::string> &field_names();
// A record name: letters, digits, '_', '-', '.' and '/' (1 to 64 characters)
bool valid_name(const std::string &name);

class KeyStore {
public:
  // tool: epdb_auth_tool's path ("" = $OOA_EPDB_AUTH_TOOL, else PATH, else /usr/bin/epdb_auth_tool)
  KeyStore(std::string db, Auth auth, std::string tool = "");
  KeyStore(const KeyStore &) = default;
  KeyStore &operator=(const KeyStore &) = default;
  ~KeyStore() { auth_.wipe(); }

  const std::string &db() const { return db_; }
  const std::string &tool() const { return tool_; }
  bool tool_found() const;

  // A new database (its folder made private first); a key file that does not exist is generated first
  Result create();
  // The record names, sorted
  Result list(std::vector<std::string> &names);
  // Add the record, or change the fields given (an empty value clears a field). fields: name=value pairs.
  Result set(const std::string &name, const std::vector<std::pair<std::string, std::string>> &fields);
  Result remove(const std::string &name);
  // One field's value, in memory only
  Result get(const std::string &name, const std::string &field, std::string &value);
  // Format, records, users (epdb_auth_tool --db-info --json; no field values)
  Result info(std::string &json);
  // Give the smart card in the reader access to the database (epdb_auth_tool --add-smartcard-cert), unlocked as
  // this store is; cert_id / slot / provider as --smartcard-cert-id, --smartcard-slot, --smartcard-provider
  Result add_smartcard(const std::string &cert_id, const std::string &slot, const std::string &provider);

private:
  Result run(std::vector<std::string> args, std::string input, std::string *out);
  std::string db_, tool_;
  Auth auth_;
};

}  // namespace keys
}  // namespace ooa

#endif  // OOA_KEYS_KEYSTORE_H
