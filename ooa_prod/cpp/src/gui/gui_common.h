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
// What the OOA windows share (wxWidgets 3.3, the static EPDB build, as osa_prod's windows):
//
//   ApiClient      the ooa engine's local HTTP JSON API (127.0.0.1:<port>, default $OOA_API_PORT or 8787): every
//                  order a window places goes through the engine's order manager, fill simulator and journal
//   WindowOptions  --port=N, --underlying=T, --snapshot=FILE (write the window to a PNG once it has data, then exit:
//                  the headless check), --help
//   ArmSnapshot    the snapshot, copied from osa_prod's osa_settings (the window's own pixels through GTK, looked
//                  up with dlsym; a screen grab is black on Wayland)
//   PayoffPanel    a P&L-at-expiry curve (green above zero, red below) with the price marked
//   ListFill       fill a report-view wxListCtrl from rows of strings, keeping the selection
// ----------------------------------------------------------- //
#ifndef OOA_GUI_COMMON_H
#define OOA_GUI_COMMON_H

#include <wx/wx.h>
#include <wx/listctrl.h>

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"

namespace ooagui {

using ojson = nlohmann::json;

struct WindowOptions {
  int port = 0;
  std::string underlying;
  std::string snapshot;
  int snapshot_delay_ms = 3000;
  // Parse argv; false (after printing usage) when the program should exit with `exit_code`
  bool Parse(int argc, char **argv, const char *program, const char *description, int &exit_code);
};

class ApiClient {
public:
  explicit ApiClient(int port = 0);
  int port() const { return port_; }
  // GET: true when the engine answered 200 with JSON
  bool Get(const std::string &path, ojson &out, std::string *error = nullptr) const;
  // POST JSON: the HTTP status (0 when the engine is not reachable)
  int Post(const std::string &path, const ojson &body, ojson &out) const;

private:
  int port_;
};

// Write the frame to `file` once ready() says it has its data (checked every 250 ms after delay_ms), then end the
// program with exit code 0 (1 when the PNG could not be written)
void ArmSnapshot(wxFrame *frame, const std::string &file, int delay_ms, std::function<bool()> ready);

class PayoffPanel : public wxPanel {
public:
  explicit PayoffPanel(wxWindow *parent);
  void SetCurve(std::vector<std::pair<double, double>> curve, double spot, const std::string &title);
  void Clear() { SetCurve({}, 0, ""); }

private:
  void OnPaint(wxPaintEvent &);
  std::vector<std::pair<double, double>> curve_;
  double spot_ = 0;
  std::string title_;
};

// The broker kill switch's button, "HALT brokers": added to `bar` when an `ooa_broker` program is found (next to
// this program, else on PATH (absolute folders only), else $OOA_REPO/cpp/bin); one click, no confirmation, runs
// `ooa_broker halt`, which stops every broker order and turns every live switch off, then says what it did.
// When no tool is found but $OOA_DATA/brokers exists, a disabled "HALT tool not found" button says so instead.
// Turning things back on is `ooa_broker resume` / `live on`, with their typed confirmations, never a button.
std::string FindBrokerTool(const std::string &exe_dir, const char *path_env, const char *repo_env);
wxButton *AddBrokerHaltButton(wxWindow *parent, wxSizer *bar);

// A report-view list: columns once (a name starting with '<' is a left-aligned text column), then rows (strings);
// keeps the selected row's first column selected
void ListColumns(wxListCtrl *l, const std::vector<std::pair<std::string, int>> &cols);
void ListFill(wxListCtrl *l, const std::vector<std::vector<std::string>> &rows);
long ListSelected(wxListCtrl *l);

std::string Num(double v, int decimals = 2);           // 1,234.56
std::string JMoney(const ojson &j, const char *k);     // a money field as text ("-" when missing)
double JD(const ojson &j, const char *k, double d = 0);
std::string JS(const ojson &j, const char *k);

}  // namespace ooagui

#endif  // OOA_GUI_COMMON_H
