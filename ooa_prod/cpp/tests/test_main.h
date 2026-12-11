// ----------------------------------------------------------- //
// C++ Header File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 11/27/2026
// Date Last Modified: 11/27/2026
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
// ----------------------------------------------------------- //
// A tiny self-contained test runner (no test framework is installed on the build hosts, and none is needed):
//
//   TEST(name) { CHECK(expr); CHECK_EQ(a, b); }
//   int main() { return ooa_test::run_all(); }
//
// Each failed check prints file:line and the expression; run_all() prints one line per test and returns 0 when
// every check passed, 1 otherwise.
// ----------------------------------------------------------- //
#ifndef OOA_TEST_MAIN_H
#define OOA_TEST_MAIN_H

#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace ooa_test {

struct Case {
  const char *name;
  std::function<void()> fn;
};

inline std::vector<Case> &cases() {
  static std::vector<Case> c;
  return c;
}
inline int &failures() {
  static int f = 0;
  return f;
}

struct Register {
  Register(const char *name, std::function<void()> fn) { cases().push_back({name, std::move(fn)}); }
};

inline void fail(const char *file, int line, const std::string &what) {
  std::cout << "    " << file << ":" << line << ": FAILED " << what << "\n";
  failures()++;
}

inline int run_all() {
  int failed_cases = 0;
  for(const Case &c : cases()) {
    int before = failures();
    c.fn();
    bool ok = failures() == before;
    if(!ok) failed_cases++;
    std::cout << (ok ? "ok   " : "FAIL ") << c.name << "\n";
  }
  std::cout << cases().size() - failed_cases << " passed, " << failed_cases << " failed, " << failures()
            << " failed checks\n";
  return failed_cases == 0 ? 0 : 1;
}

}  // namespace ooa_test

#define OOA_CAT2(a, b) a##b
#define OOA_CAT(a, b) OOA_CAT2(a, b)
#define TEST(name)                                                                     \
  static void OOA_CAT(test_, name)();                                                  \
  static ooa_test::Register OOA_CAT(reg_, name)(#name, OOA_CAT(test_, name));          \
  static void OOA_CAT(test_, name)()

#define CHECK(expr)                                                                    \
  do {                                                                                 \
    if(!(expr)) ooa_test::fail(__FILE__, __LINE__, #expr);                             \
  } while(0)

#define CHECK_EQ(a, b)                                                                 \
  do {                                                                                 \
    auto _va = (a);                                                                    \
    auto _vb = (b);                                                                    \
    if(!(_va == _vb)) {                                                                \
      std::ostringstream _os;                                                          \
      _os << #a " == " #b " (" << _va << " vs " << _vb << ")";                         \
      ooa_test::fail(__FILE__, __LINE__, _os.str());                                   \
    }                                                                                  \
  } while(0)

#endif  // OOA_TEST_MAIN_H
