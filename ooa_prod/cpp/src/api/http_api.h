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
// ApiServer: a small HTTP/1.1 JSON API over a running Session, mirroring the CLI (virtual orders only).
// It listens on 127.0.0.1 by default (gxSocket; plain HTTP on the loopback only: it is a local monitor, the
// orders it takes are virtual, and DataReel's TLS server needs a certificate the browser would not trust). One
// DataReel ThreadPool worker runs the accept loop and serves the connections one after another, reading the session
// under its lock.
//
//   GET  /api/account | /api/pnl | /api/positions | /api/orders | /api/clock
//   GET  /api/quote?symbol=OCC          GET /api/chain?underlying=TICKER     (the session's latest quotes)
//   POST /api/order   {"intent": "BTO", "symbol": "...", "qty": 1, "limit": "2.10", "type": "limit",
//                      "stop": "1.50", "tif": "DAY", "tag": "...", "decision": {...},
//                      "legs": [{"intent": "BTO", "symbol": "...", "ratio": 1}, ...]}   -> {"order_id", "state", ...}
//   POST /api/cancel  {"order_id": 3}
//   GET  /, /<file>                      static files from the web folder (the UI), when one is given
// ----------------------------------------------------------- //
#ifndef OOA_API_HTTP_API_H
#define OOA_API_HTTP_API_H

#include <atomic>
#include <memory>
#include <string>

#include "session.h"

namespace ooa {

struct HttpRequest {
  std::string method, target, path, query, body;
  std::string param(const std::string &name) const;   // a query parameter (URL-decoded)
};

struct HttpResponse {
  int status = 200;
  std::string content_type = "application/json";
  std::string body;
};

// The router, usable without sockets (tests)
HttpResponse api_handle(Session &s, const HttpRequest &req, const std::string &web_dir);

class ApiServer {
public:
  ApiServer(Session &s, std::string web_dir = "");
  ~ApiServer();
  // Listen (0 = any free port); returns 0 when listening
  int start(int port, const std::string &bind = "127.0.0.1");
  void stop();
  int port() const { return port_; }
  const std::string &error() const { return error_; }

private:
  void accept_loop();
  Session &s_;
  std::string web_dir_;
  int port_ = 0;
  std::string error_;
  std::atomic<bool> stopping_{false};
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// One request over a fresh connection to 127.0.0.1:port (tests and the CLI): returns the status, fills body
int http_local_request(int port, const std::string &method, const std::string &target, const std::string &body,
                       std::string &response_body);

}  // namespace ooa

#endif  // OOA_API_HTTP_API_H
