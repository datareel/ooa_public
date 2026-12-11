// ----------------------------------------------------------- //
// C++ Source Code File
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
// The OOA windows' shared pieces (see gui_common.h).
// ----------------------------------------------------------- //
#include "gui_common.h"

#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>

#include <wx/dcbuffer.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>

#include "http_api.h"
#include "view_common.h"

namespace ooagui {

using namespace osamon;

bool WindowOptions::Parse(int argc, char **argv, const char *program, const char *description, int &exit_code) {
  const char *env = std::getenv("OOA_API_PORT");
  port = env && *env ? std::atoi(env) : 8787;
  for(int i = 1; i < argc; i++) {
    std::string a = argv[i], v;
    std::size_t eq = a.find('=');
    if(eq != std::string::npos) {
      v = a.substr(eq + 1);
      a.erase(eq);
    }
    if(a == "--port") port = std::atoi(v.c_str());
    else if(a == "--underlying") underlying = v;
    else if(a == "--snapshot") snapshot = v;
    else if(a == "--snapshot-delay") snapshot_delay_ms = std::atoi(v.c_str());
    else if(a == "--help" || a == "-?" || a == "--version") {
      std::cout << description << "\nUsage: " << program
                << " [--port=N] [--underlying=TICKER] [--snapshot=FILE.png]\n"
                   "  --port=N           the ooa engine's API port (default $OOA_API_PORT or 8787; start an engine with\n"
                   "                     automate/ooa_engine.sh demo|live)\n"
                   "  --underlying=T     the ticker to show first\n"
                   "  --snapshot=FILE    write the window to a PNG once it has its data, then exit\n";
      exit_code = 0;
      return false;
    } else {
      std::cerr << "ERROR - Unknown argument " << argv[i] << "\n";
      exit_code = 1;
      return false;
    }
  }
  return true;
}

ApiClient::ApiClient(int port) : port_(port > 0 ? port : 8787) {}

bool ApiClient::Get(const std::string &path, ojson &out, std::string *error) const {
  std::string body;
  int st = ooa::http_local_request(port_, "GET", path, "", body);
  if(st == 0) {
    if(error) *error = "the ooa engine is not answering on 127.0.0.1:" + std::to_string(port_);
    return false;
  }
  out = ojson::parse(body, nullptr, false);
  if(st != 200 || out.is_discarded()) {
    if(error) *error = out.is_object() && out.contains("error") ? out["error"].get<std::string>() : "HTTP " + std::to_string(st);
    return false;
  }
  return true;
}

int ApiClient::Post(const std::string &path, const ojson &body, ojson &out) const {
  std::string resp;
  int st = ooa::http_local_request(port_, "POST", path, body.dump(), resp);
  out = ojson::parse(resp, nullptr, false);
  if(out.is_discarded()) out = ojson::object();
  return st;
}

void ArmSnapshot(wxFrame *frame, const std::string &file, int delay_ms, std::function<bool()> ready) {
  wxTimer *t = new wxTimer(frame);
  auto started = new wxLongLong(wxGetLocalTimeMillis());
  frame->Bind(wxEVT_TIMER, [=](wxTimerEvent &ev) {
    if(ev.GetTimer().GetId() != t->GetId()) {
      ev.Skip();
      return;
    }
    if(wxGetLocalTimeMillis() - *started < delay_ms || (!ready() && wxGetLocalTimeMillis() - *started < 30000)) return;
    t->Stop();
    wxYield();
    bool ok = false;
    void *get_window = dlsym(RTLD_DEFAULT, "gtk_widget_get_window");
    void *from_window = dlsym(RTLD_DEFAULT, "gdk_pixbuf_get_from_window");
    void *save = dlsym(RTLD_DEFAULT, "gdk_pixbuf_save");
    if(get_window && from_window && save && frame->GetHandle()) {
      void *gw = ((void *(*)(void *))get_window)(frame->GetHandle());
      wxSize cs = frame->GetSize();
      void *pix = gw ? ((void *(*)(void *, int, int, int, int))from_window)(gw, 0, 0, cs.x, cs.y) : nullptr;
      if(pix) ok = ((int (*)(void *, const char *, const char *, void **, ...))save)(pix, file.c_str(), "png", nullptr, nullptr) != 0;
    }
    if(!ok) {
      wxRect r = frame->GetScreenRect();
      wxScreenDC sdc;
      wxBitmap bmp(r.width, r.height);
      wxMemoryDC m(bmp);
      m.Blit(0, 0, r.width, r.height, &sdc, r.x, r.y);
      m.SelectObject(wxNullBitmap);
      ok = bmp.SaveFile(file, wxBITMAP_TYPE_PNG);
    }
    std::cerr << (ok ? "Snapshot written: " : "ERROR - Cannot write ") << file << "\n";
    std::fflush(nullptr);
    std::_Exit(ok ? 0 : 1);
  });
  t->Start(250);
}

PayoffPanel::PayoffPanel(wxWindow *parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(360, 180)) {
  SetBackgroundStyle(wxBG_STYLE_PAINT);
  Bind(wxEVT_PAINT, &PayoffPanel::OnPaint, this);
}

void PayoffPanel::SetCurve(std::vector<std::pair<double, double>> curve, double spot, const std::string &title) {
  curve_ = std::move(curve);
  spot_ = spot;
  title_ = title;
  Refresh();
}

void PayoffPanel::OnPaint(wxPaintEvent &) {
  wxAutoBufferedPaintDC dc(this);
  wxSize sz = GetClientSize();
  dc.SetBackground(wxBrush(pal.surface));
  dc.Clear();
  wxFont f = UiFont(8.5), fb = UiFont(9, true);
  Text(dc, title_.empty() ? "Payoff at expiry" : title_, 8, 4, pal.text, fb);
  if(curve_.size() < 2) {
    Text(dc, "Preview an order (or hold positions) to see its payoff", 8, sz.y / 2, pal.muted, f);
    return;
  }
  const int L = 62, R = 10, T = 24, B = 22;
  double x0 = curve_.front().first, x1 = curve_.back().first, y0 = 0, y1 = 0;
  for(auto &p : curve_) {
    y0 = std::min(y0, p.second);
    y1 = std::max(y1, p.second);
  }
  if(y1 - y0 < 1e-9) y1 = y0 + 1;
  double pad = (y1 - y0) * 0.08;
  y0 -= pad;
  y1 += pad;
  auto X = [&](double v) { return L + (int)std::lround((v - x0) / (x1 - x0) * (sz.x - L - R)); };
  auto Y = [&](double v) { return T + (int)std::lround((y1 - v) / (y1 - y0) * (sz.y - T - B)); };
  dc.SetPen(wxPen(pal.grid, 1));
  dc.DrawLine(L, Y(0), sz.x - R, Y(0));
  Text(dc, "0", L - 14, Y(0) - 7, pal.muted, f);
  Text(dc, Money(y1 - pad), 2, T - 6, pal.muted, f);
  Text(dc, Money(y0 + pad), 2, sz.y - B - 8, pal.muted, f);
  Text(dc, Num(x0), L, sz.y - B + 4, pal.muted, f);
  std::string hi = Num(x1);
  Text(dc, hi, sz.x - R - TextWidth(dc, hi, f), sz.y - B + 4, pal.muted, f);
  if(spot_ > x0 && spot_ < x1) {
    dc.SetPen(wxPen(pal.accent, 1, wxPENSTYLE_SHORT_DASH));
    dc.DrawLine(X(spot_), T, X(spot_), sz.y - B);
    Text(dc, "spot " + Num(spot_), X(spot_) + 4, T, pal.accent, f);
  }
  for(std::size_t i = 1; i < curve_.size(); i++) {
    double a = curve_[i - 1].second, b = curve_[i].second;
    dc.SetPen(wxPen((a + b) / 2 >= 0 ? pal.up : pal.down, 2));
    dc.DrawLine(X(curve_[i - 1].first), Y(a), X(curve_[i].first), Y(b));
  }
}

void ListColumns(wxListCtrl *l, const std::vector<std::pair<std::string, int>> &cols) {
  for(std::size_t i = 0; i < cols.size(); i++) {
    // The first column and any named with a leading '<' are left aligned (text); the rest right aligned (numbers)
    bool left = i == 0 || (!cols[i].first.empty() && cols[i].first[0] == '<');
    std::string name = !cols[i].first.empty() && cols[i].first[0] == '<' ? cols[i].first.substr(1) : cols[i].first;
    l->InsertColumn(i, wxString::FromUTF8(name), left ? wxLIST_FORMAT_LEFT : wxLIST_FORMAT_RIGHT, cols[i].second);
  }
}

long ListSelected(wxListCtrl *l) { return l->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED); }

void ListFill(wxListCtrl *l, const std::vector<std::vector<std::string>> &rows) {
  long sel = ListSelected(l);
  wxString key = sel >= 0 ? l->GetItemText(sel) : wxString();
  l->Freeze();
  if((long)rows.size() != l->GetItemCount()) {
    l->DeleteAllItems();
    for(std::size_t i = 0; i < rows.size(); i++) l->InsertItem(i, "");
  }
  for(std::size_t i = 0; i < rows.size(); i++)
    for(std::size_t c = 0; c < rows[i].size() && (int)c < l->GetColumnCount(); c++)
      if(l->GetItemText(i, c) != wxString::FromUTF8(rows[i][c])) l->SetItem(i, c, wxString::FromUTF8(rows[i][c]));
  if(!key.empty())
    for(std::size_t i = 0; i < rows.size(); i++)
      if(!rows[i].empty() && wxString::FromUTF8(rows[i][0]) == key) {
        l->SetItemState(i, wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED);
        break;
      }
  l->Thaw();
}

std::string Num(double v, int decimals) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.*f", decimals, v);
  std::string s = buf, out;
  std::size_t dot = s.find('.');
  std::size_t end = dot == std::string::npos ? s.size() : dot;
  std::size_t start = (s[0] == '-') ? 1 : 0;
  for(std::size_t i = 0; i < s.size(); i++) {
    out += s[i];
    if(i >= start && i + 1 < end && (end - i - 1) % 3 == 0) out += ',';
  }
  return out;
}

double JD(const ojson &j, const char *k, double d) {
  return j.is_object() && j.contains(k) && j[k].is_number() ? j[k].get<double>() : d;
}

std::string JS(const ojson &j, const char *k) {
  if(!j.is_object() || !j.contains(k) || j[k].is_null()) return "";
  return j[k].is_string() ? j[k].get<std::string>() : j[k].dump();
}

std::string JMoney(const ojson &j, const char *k) {
  if(!j.is_object() || !j.contains(k) || !j[k].is_number()) return "-";
  return Num(j[k].get<double>());
}

std::string FindBrokerTool(const std::string &exe_dir, const char *path_env, const char *repo_env) {
  namespace fs = std::filesystem;
  auto runnable = [](const fs::path &p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec) && ::access(p.c_str(), X_OK) == 0;
  };
  if(!exe_dir.empty() && runnable(fs::path(exe_dir) / "ooa_broker")) return (fs::path(exe_dir) / "ooa_broker").string();
  if(path_env) {
    std::string path(path_env);
    size_t at = 0;
    while(at <= path.size()) {
      size_t end = path.find(':', at);
      if(end == std::string::npos) end = path.size();
      std::string dir = path.substr(at, end - at);
      // only absolute folders: an empty or relative PATH entry would run whatever sits in the current folder
      if(!dir.empty() && dir[0] == '/' && runnable(fs::path(dir) / "ooa_broker")) return (fs::path(dir) / "ooa_broker").string();
      at = end + 1;
    }
  }
  if(repo_env && *repo_env) {
    fs::path p = fs::path(repo_env) / "cpp" / "bin" / "ooa_broker";
    if(runnable(p)) return p.string();
  }
  return "";
}

wxButton *AddBrokerHaltButton(wxWindow *parent, wxSizer *bar) {
  wxFileName exe(wxStandardPaths::Get().GetExecutablePath());
  std::string tool = FindBrokerTool(exe.GetPath().ToStdString(), std::getenv("PATH"), std::getenv("OOA_REPO"));
  if(tool.empty()) {
    // no tool here: say so where brokers are set up, so a missing button is never mistaken for "nothing to halt"
    const char *data = std::getenv("OOA_DATA");
    std::string dir = (data && *data) ? std::string(data) : (std::getenv("HOME") ? std::string(std::getenv("HOME")) + "/ooa_data" : "");
    std::error_code ec;
    if(dir.empty() || !std::filesystem::is_directory(std::filesystem::path(dir) / "brokers", ec)) return nullptr;
    wxButton *b = new wxButton(parent, wxID_ANY, "HALT tool not found");
    b->SetToolTip("Brokers are set up (" + dir + "/brokers) but no ooa_broker program was found next to this window, "
                  "on PATH or in $OOA_REPO/cpp/bin: run ooa_broker halt in a terminal to stop broker orders.");
    b->Disable();
    bar->Add(b, 0, wxLEFT | wxALIGN_CENTER_VERTICAL, 8);
    return b;
  }
  wxButton *b = new wxButton(parent, wxID_ANY, "HALT brokers");
  b->SetBackgroundColour(wxColour(192, 32, 32));
  b->SetForegroundColour(*wxWHITE);
  b->SetToolTip("Stop every broker order now and turn every live switch off (no confirmation)");
  bar->Add(b, 0, wxLEFT | wxALIGN_CENTER_VERTICAL, 8);
  b->Bind(wxEVT_BUTTON, [parent, tool](wxCommandEvent &) {
    wxArrayString out, err;
    long rc = wxExecute("\"" + wxString(tool) + "\" halt --reason \"HALT button\"", out, err, wxEXEC_SYNC);
    wxString text;
    if(rc == 0) {
      text = "HALT is on: no broker orders are sent and every live switch is off.\n\n"
             "To trade again: ooa_broker resume --confirm RESUME (the live switches stay off).";
    } else {
      text = "HALT failed (exit " + wxString::Format("%ld", rc) + "):\n";
      for(const auto &l : err) text += l + "\n";
      text += "\nRun ooa_broker halt in a terminal.";
    }
    wxMessageBox(text, "HALT brokers", rc == 0 ? wxICON_INFORMATION : wxICON_ERROR, parent);
  });
  return b;
}

}  // namespace ooagui
