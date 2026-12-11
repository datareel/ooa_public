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
// The AI traders' model backends (the same four as osa_prod's AI trader cores, cpp/osa_trader/agent_runner.h):
//
//   rules        a fixed rules model (rules_model.h, 12/08/2026): style "personal" is OSA's personal core for options; its
//                settings in "params"; no AI, no cost
//   stub         a deterministic rules model in C++ (tests, demos, offline): it reads the same context and writes
//                the same plan JSON as an AI would. Styles: directional (debit verticals with the options flow),
//                premium (iron condors when the flow is balanced), naked (proposes uncovered short puts: the risk
//                gate's test)
//   claude_code  headless `claude -p` with the prompt, run with fork/execvp (no shell) in the run's folder, its tools
//                limited to reading that folder and writing the one decision file, no MCP servers, a time limit; the
//                logged-in Claude Code (auth "cli") or ANTHROPIC_API_KEY in its environment
//   command      any other AI agent's CLI: argv with {prompt_file}, {context_file}, {decision_file}, {folder}, {model},
//                {repo} (OOA_REPO, the ooa_prod checkout) filled in; its key, when it needs one, from the
//                key_env environment variable into its environment only
//   api          one Anthropic Messages API request (DataReel's HTTPS client): the prompt as the system prompt, the
//                context as the user message, the reply's JSON as the decision. Key: ANTHROPIC_API_KEY (or key_env)
//
// Keys come ONLY from the environment (a secrets loader such as drsecrets put them there) or OOA's encrypted
// key store (keys/key_source.h: `ooa keys`, EPDB). No plain text key file is ever read: a model config with "key_file" is refused (12/10/2026). No live
// trading key is ever accepted: OOA trades a virtual account only, and a key_env whose name marks a live or
// trading account (is_live_key_name) is refused. Keys are never logged, printed, written or put in argv. Every backend returns the decision text, the cost in
// dollars when known, and why it failed.
// ----------------------------------------------------------- //
#ifndef OOA_AGENTS_AI_MODEL_H
#define OOA_AGENTS_AI_MODEL_H

#include <memory>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace ooa {

struct ModelConfig {
  std::string backend = "stub";   // stub | rules | claude_code | command | api
  std::string model;              // the model name (config only; never in the code)
  std::string style = "directional";   // stub and rules
  nlohmann::json params;               // rules: the settings (rules_params fills in the rest)
  std::vector<std::string> command;    // command backend argv template
  std::string auth = "cli";       // claude_code: cli (its own login) | api_key
  std::string key_env;            // command / api: the key's environment variable (the only key source)
  bool key_file_given = false;    // the config named a "key_file": refused (no plain text keys, 12/10/2026)
  std::string claude = "claude";  // the claude executable
  int timeout_sec = 300;
  int max_tokens = 8000;
  double price_in = 0, price_out = 0;   // api: dollars per million tokens (cost); 0 = unknown
};

ModelConfig model_config_from_json(const nlohmann::json &j);

struct ModelReply {
  bool ok = false;
  std::string decision;   // the decision JSON text
  double cost_usd = 0;
  std::string why;        // when not ok
  std::string log;        // what to keep in runs.log (never a key)
};

class AiModel {
public:
  virtual ~AiModel() = default;
  // prompt: the instructions; context_file: the context JSON (written by the trader); decision_file: where a CLI
  // agent writes its decision; folder: the run's folder
  virtual ModelReply decide(const std::string &prompt, const std::string &context_file, const std::string &decision_file,
                            const std::string &folder) = 0;
};

std::unique_ptr<AiModel> make_model(const ModelConfig &cfg);

// The stub's decision from a context (exposed for tests)
nlohmann::json stub_plan(const nlohmann::json &context, const std::string &style);

// True when an environment variable name marks a live or trading account's key (LIVE, TRADE, a broker's
// account): OOA never accepts one
bool is_live_key_name(const std::string &env_name);

// A key: the environment, else OOA's encrypted key store ("" when absent or refused; why says which). Never from a
// plain text file (keys/key_source.h).
std::string load_key(const std::string &env_name, std::string *why = nullptr);

}  // namespace ooa

#endif  // OOA_AGENTS_AI_MODEL_H
