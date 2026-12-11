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
// ooa_vol_surface: the OOA vol surface and what-if window (read only): an underlying's smiles (IV by strike, one
// line per expiry, with the calendar check) and the book's P&L on a grid of spot shifts and vol shifts some days
// forward. Data from /api/surface and /api/whatif.
//
//   ooa_vol_surface [--port=N] [--underlying=T] [--snapshot=FILE]
// ----------------------------------------------------------- //
#include <wx/wx.h>
#include <wx/dcbuffer.h>
#include <wx/listctrl.h>
#include <wx/spinctrl.h>

#include <cmath>

#include "gui_common.h"
#include "view_common.h"

using namespace osamon;
using namespace ooagui;

namespace {

WindowOptions options;

class SmilePanel : public wxPanel {
public:
  explicit SmilePanel(wxWindow *p) : wxPanel(p, wxID_ANY, wxDefaultPosition, wxSize(-1, 320)) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &SmilePanel::OnPaint, this);
  }
  void Set(const ojson &s) {
    s_ = s;
    Refresh();
  }

private:
  void OnPaint(wxPaintEvent &) {
    static const char *colours[] = {"#2f6fb0", "#b0582f", "#3c8a4a", "#7a4fa8", "#a8862f", "#2f8f8f", "#a83f6a"};
    wxAutoBufferedPaintDC dc(this);
    wxSize sz = GetClientSize();
    dc.SetBackground(wxBrush(pal.surface));
    dc.Clear();
    wxFont f = UiFont(8.5);
    if(!s_.is_object() || !s_.contains("smiles") || s_["smiles"].empty()) {
      Text(dc, "No smile yet: enter an underlying with two-sided quotes", 10, sz.y / 2, pal.muted, UiFont(9));
      return;
    }
    double x0 = 1e300, x1 = 0, y0 = 1e300, y1 = 0;
    for(const ojson &sm : s_["smiles"])
      for(const ojson &p : sm["points"]) {
        x0 = std::min(x0, JD(p, "strike"));
        x1 = std::max(x1, JD(p, "strike"));
        y0 = std::min(y0, JD(p, "iv"));
        y1 = std::max(y1, JD(p, "iv"));
      }
    if(x1 <= x0) x1 = x0 + 1;
    if(y1 - y0 < 0.01) {
      y0 -= 0.01;
      y1 += 0.01;
    }
    int L = 56, R = 160, T = 26, B = 24;
    auto X = [&](double v) { return L + (int)std::lround((v - x0) / (x1 - x0) * (sz.x - L - R)); };
    auto Y = [&](double v) { return T + (int)std::lround((y1 - v) / (y1 - y0) * (sz.y - T - B)); };
    Text(dc, "Implied volatility by strike (" + JS(s_, "underlying") + " spot " + Num(JD(s_, "spot")) + "; calendar check " + JS(s_, "calendar_check") + ")", 8, 4, pal.text,
         UiFont(9, true));
    for(int i = 0; i <= 4; i++) {
      double v = y0 + (y1 - y0) * i / 4;
      dc.SetPen(wxPen(pal.grid, 1));
      dc.DrawLine(L, Y(v), sz.x - R, Y(v));
      Text(dc, Num(v * 100, 1) + "%", 4, Y(v) - 7, pal.muted, f);
    }
    Text(dc, Num(x0), L, sz.y - B + 4, pal.muted, f);
    std::string hi = Num(x1);
    Text(dc, hi, sz.x - R - TextWidth(dc, hi, f), sz.y - B + 4, pal.muted, f);
    int k = 0;
    for(const ojson &sm : s_["smiles"]) {
      wxColour c(colours[k % 7]);
      dc.SetPen(wxPen(c, 2));
      dc.SetBrush(wxBrush(c));
      const ojson &pts = sm["points"];
      for(std::size_t i = 0; i < pts.size(); i++) {
        int x = X(JD(pts[i], "strike")), y = Y(JD(pts[i], "iv"));
        dc.DrawCircle(x, y, 3);
        if(i) dc.DrawLine(X(JD(pts[i - 1], "strike")), Y(JD(pts[i - 1], "iv")), x, y);
      }
      Text(dc, JS(sm, "expiry") + "  (" + std::to_string(pts.size()) + ")", sz.x - R + 12, T + k * 18, c, f);
      k++;
    }
  }
  ojson s_;
};

class SurfaceFrame : public wxFrame {
public:
  SurfaceFrame() : wxFrame(nullptr, wxID_ANY, "OOA Vol Surface and What-if"), api_(options.port), timer_(this) {
    SetOoaIcons(this);
    AddOoaHelpMenu(this);
    SetBackgroundColour(pal.bg);
    wxPanel *root = new wxPanel(this);
    wxBoxSizer *rs = new wxBoxSizer(wxVERTICAL);
    wxBoxSizer *bar = new wxBoxSizer(wxHORIZONTAL);
    bar->Add(new wxStaticText(root, wxID_ANY, "Underlying"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    und_ = new wxTextCtrl(root, wxID_ANY, options.underlying, wxDefaultPosition, wxSize(90, -1), wxTE_PROCESS_ENTER);
    bar->Add(und_, 0, wxRIGHT, 16);
    bar->Add(new wxStaticText(root, wxID_ANY, "What-if: days forward"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    days_ = new wxSpinCtrl(root, wxID_ANY, "0", wxDefaultPosition, wxSize(80, -1), wxSP_ARROW_KEYS, 0, 365, 0);
    bar->Add(days_, 0, wxRIGHT, 8);
    wxButton *refresh = new wxButton(root, wxID_ANY, "Refresh");
    bar->Add(refresh, 0);
    rs->Add(bar, 0, wxALL, 6);
    smile_ = new SmilePanel(root);
    rs->Add(smile_, 1, wxEXPAND | wxALL, 4);
    rs->Add(new wxStaticText(root, wxID_ANY, "Book P&&L by spot shift (rows) and vol shift (columns, points)"), 0, wxLEFT | wxTOP, 6);
    grid_ = new wxListCtrl(root, wxID_ANY, wxDefaultPosition, wxSize(-1, 200), wxLC_REPORT);
    ListColumns(grid_, {{"Spot", 90}, {"vol -10", 110}, {"vol -5", 110}, {"vol 0", 110}, {"vol +5", 110}, {"vol +10", 110}});
    rs->Add(grid_, 0, wxEXPAND | wxALL, 4);
    root->SetSizer(rs);
    und_->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent &) { Load(); });
    refresh->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { Load(); });
    days_->Bind(wxEVT_SPINCTRL, [this](wxSpinEvent &) { Load(); });
    Bind(wxEVT_TIMER, [this](wxTimerEvent &e) {
      if(e.GetTimer().GetId() != timer_.GetId()) {
        e.Skip();
        return;
      }
      Load();
    });
    timer_.Start(10000);
    OpenSize(this, wxSize(1000, 720));
    Load();
  }
  bool HasData() const { return loaded_; }

private:
  void Load() {
    std::string u = und_->GetValue().Upper().ToStdString();
    ojson s, w;
    if(!u.empty() && api_.Get("/api/surface?underlying=" + u, s)) smile_->Set(s);
    if(api_.Get("/api/whatif?spot=-10,-5,-2,0,2,5,10&vol=-10,-5,0,5,10&days=" + std::to_string(days_->GetValue()), w)) {
      std::vector<std::vector<std::string>> rows;
      for(double sp : {-10.0, -5.0, -2.0, 0.0, 2.0, 5.0, 10.0}) {
        std::vector<std::string> row{(sp > 0 ? "+" : "") + Num(sp, 0) + "%"};
        for(double v : {-10.0, -5.0, 0.0, 5.0, 10.0})
          for(const ojson &g : w["grid"])
            if(std::fabs(JD(g, "spot_pct") - sp) < 1e-9 && std::fabs(JD(g, "vol_points") - v) < 1e-9) row.push_back(Num(JD(g, "pnl")));
        rows.push_back(row);
      }
      ListFill(grid_, rows);
      loaded_ = u.empty() || s.is_object();
    }
  }
  ApiClient api_;
  wxTimer timer_;
  wxTextCtrl *und_;
  wxSpinCtrl *days_;
  SmilePanel *smile_;
  wxListCtrl *grid_;
  bool loaded_ = false;
};

}  // namespace

class SurfaceApp : public wxApp {
public:
  bool OnInit() override {
    SetAppName("ooa_vol_surface");
    pal.Load();
    SurfaceFrame *f = new SurfaceFrame();
    f->Show();
    if(!options.snapshot.empty()) ArmSnapshot(f, options.snapshot, options.snapshot_delay_ms, [f] { return f->HasData(); });
    return true;
  }
};

wxIMPLEMENT_APP_NO_MAIN(SurfaceApp);

int main(int argc, char **argv) {
  int code = 0;
  if(!options.Parse(argc, argv, "ooa_vol_surface", "OOA Vol Surface and What-if", code)) return code;
  int one = 1;
  return wxEntry(one, argv);
}
