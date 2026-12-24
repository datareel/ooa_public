// ----------------------------------------------------------- //
// C++ Source Code File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 12/09/2026
// Date Last Modified: 12/09/2026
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
// The public stub of the fixed rules core (rules_model.cpp): a plan with no trades, settings passed through.
// ----------------------------------------------------------- //
#include "rules_model.h"
#include "test_main.h"

using J = nlohmann::json;
using namespace ooa;

TEST(rules_stub_plan) {
  J p = rules_plan(J{{"underlyings", J::array()}}, "any", J::object());
  CHECK_EQ(p.value("schema", ""), std::string("options_plan/1"));
  CHECK(p["entries"].empty());
  CHECK(p["exits"].empty());
  CHECK(p.value("reason", "").find("not in the public source") != std::string::npos);
  CHECK_EQ(rules_params("any", {{"entry_pct", 2}})["entry_pct"].get<int>(), 2);
  CHECK(rules_params_error("any", J::object()).empty());
}

int main() { return ooa_test::run_all(); }
