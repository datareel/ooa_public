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
// Where OOA's keys come from (secret()), in order:
//   1. the environment: a secrets loader the node runs (drsecrets.sh, a person's `read -rs`) put the key there;
//   2. OOA's encrypted key store (keystore.h, `ooa keys`, the default), opened once a process and unlocked by
//      a. OOA_KEYS_KEY_FILE (an EPDB key file), OOA_KEYS_RSA=1 (the user's EPDB RSA key;
//         OOA_KEYS_RSA_PASSPHRASE_FILE when it has one), or OOA_KEYS_SMARTCARD=1 (the PIN at a terminal),
//      b. else the saved KMS / vault / command settings (`ooa keys kms setup`, unlock.h),
//      c. else the password, asked with no echo when a person runs the command at a terminal.
//
// Never a plain text key file. Never a live trading key: OOA trades a virtual account only, and a name that marks
// a live or broker account's key is refused before anything is read (is_live_key_name).
//
// The store's records (record_for): APCA_API_KEY_ID / APCA_API_SECRET_KEY are the alpaca record's username /
// password; any other NAME is the record named by NAME in lower case without its _API_KEY / _KEY / _TOKEN ending
// (ANTHROPIC_API_KEY -> anthropic, GEMINI_API_KEY -> gemini), its password field.
// ----------------------------------------------------------- //
#ifndef OOA_KEYS_KEY_SOURCE_H
#define OOA_KEYS_KEY_SOURCE_H

#include <string>

namespace ooa {
namespace keys {

// True when an environment variable name marks a live or trading account's key (LIVE, TRADE, TRADING, a broker's
// name, BROKER): OOA never accepts one
bool is_live_key_name(const std::string &env_name);

// The keys database: $OOA_KEYS_DB, else ~/.config/ooa/keys/ooa_keys.ehd
std::string default_keys_db();

// The store record and field that hold an environment variable's key (false: not a name a record can have)
bool record_for(const std::string &env_name, std::string &record, std::string &field);

// A key, in memory only ("" when absent or refused; why says which, never a value). Always refuses a live key.
std::string secret(const std::string &env_name, std::string *why = nullptr);

// A live broker key, for the broker code only (owner 12/10/2026: OOA may accept live keys for the user's own
// account, from the encrypted store or the environment only): the environment, then the encrypted store, as secret(),
// without the live name refusal. Never a plain text key file. Reading a key sends no order: the broker code's live
// switch (off by default, a typed confirm to turn on), its limits, throttles and kill switch decide that.
std::string live_key(const std::string &env_name, std::string *why = nullptr);

// Save a renewed session secret (a broker's 2FA token) into the encrypted store under env_name's record and field,
// and into this process's cache. Only when the store is already open in this process (never prompts, never writes
// any other file). false + why (never a value) when it cannot be saved.
bool save_key(const std::string &env_name, const std::string &value, std::string *why = nullptr);

// The command line allows the password prompt (a person at a terminal); libraries and tests never prompt
void allow_password_prompt(bool allow);

// Give this process a new value for a key while it runs (the host's reload, after its test): secret() then returns it
// in place of the environment's or the store's. An empty value takes it back. In memory only.
void set_key(const std::string &env_name, const std::string &value);

// Read a key again from its source, past what this process has read before: the refresh program in OOA_KEYS_REFRESH
// (a node whose keys come from a secrets loader: automate/ooa_keys_refresh.sh NAME prints the value into a pipe), else
// OOA's key store opened again, else the environment. The keys in use are not changed. "" + why (never a value).
std::string read_again(const std::string &env_name, std::string *why = nullptr);

// Forget the opened store and every value read (tests; a new unlock on the next secret())
void reset_key_source();

}  // namespace keys
}  // namespace ooa

#endif  // OOA_KEYS_KEY_SOURCE_H
