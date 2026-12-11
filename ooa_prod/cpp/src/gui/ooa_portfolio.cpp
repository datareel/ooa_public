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
// ooa_portfolio: the OOA portfolio and P&L window (read only): account cards, positions with their Greeks and the
// book's totals, daily P&L (equity by close), Greek P&L attribution since the last close, and the book's payoff
// at its first expiry. Data from the ooa engine's API (/api/account, /api/greeks, /api/positions, /api/history,
// /api/attribution, /api/payoff), refreshed every 3 seconds.
//
//   ooa_portfolio [--port=N] [--snapshot=FILE]
// ----------------------------------------------------------- //
#include <wx/wx.h>
#include <wx/dcbuffer.h>
#include <wx/listctrl.h>
#include <wx/notebook.h>

#include <cmath>

#include "gui_common.h"
#include "view_common.h"

using namespace osamon;
using namespace ooagui;

namespace {

WindowOptions options;

// The account cards across the top (osamon::Card)
class CardsPanel : public wxPanel {
public:
  explicit CardsPanel(wxWindow *p) : wxPanel(p, wxID_ANY, wxDefaultPosition, wxSize(-1, 86)) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, [this](wxPaintEvent &) {
      wxAutoBufferedPaintDC dc(this);
      dc.SetBackground(wxBrush(pal.bg));
      dc.Clear();
      if(!a_.is_object()) {
        Text(dc, err_.empty() ? "connecting..." : err_, 10, 30, pal.down, UiFont(10));
        return;
      }
      struct C {
        const char *label, *key;
        bool signed_colour;
      } cards[] = {{"Equity", "equity", false},       {"Cash", "cash", false},           {"Buying power", "buying_power", false},
                   {"Realized", "realized", true},     {"Unrealized", "unrealized", true}, {"Fees", "fees", false},
                   {"Delta (shares)", "_delta", true}, {"Theta / day", "_theta", true}};
      int n = 8, w = (GetClientSize().x - 10) / n - 6;
      for(int i = 0; i < n; i++) {
        double v = cards[i].key[0] == '_' ? JD(g_, cards[i].key + 1) : JD(a_, cards[i].key);
        wxColour c = cards[i].signed_colour ? (v > 0 ? pal.up : v < 0 ? pal.down : pal.text) : pal.text;
        Card(dc, 6 + i * (w + 6), 6, w, 72, cards[i].label, Num(v), c, {}, pal.border);
      }
    });
  }
  void Set(const ojson &a, const ojson &g, const std::string &err) {
    a_ = a;
    g_ = g;
    err_ = err;
    Refresh();
  }

private:
  ojson a_, g_;
  std::string err_;
};

// Equity by close as a line
class EquityPanel : public wxPanel {
public:
  explicit EquityPanel(wxWindow *p) : wxPanel(p, wxID_ANY, wxDefaultPosition, wxSize(-1, 160)) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, [this](wxPaintEvent &) {
      wxAutoBufferedPaintDC dc(this);
      wxSize sz = GetClientSize();
      dc.SetBackground(wxBrush(pal.surface));
      dc.Clear();
      Text(dc, "Equity at each close", 8, 4, pal.text, UiFont(9, true));
      if(pts_.size() < 2) {
        Text(dc, "Needs two closes", 8, sz.y / 2, pal.muted, UiFont(9));
        return;
      }
      double lo = pts_[0], hi = pts_[0];
      for(double v : pts_) {
        lo = std::min(lo, v);
        hi = std::max(hi, v);
      }
      if(hi - lo < 1) hi = lo + 1;
      int L = 70, R = 10, T = 24, B = 12;
      auto X = [&](std::size_t i) { return L + (int)(i * (sz.x - L - R) / (pts_.size() - 1)); };
      auto Y = [&](double v) { return T + (int)std::lround((hi - v) / (hi - lo) * (sz.y - T - B)); };
      Text(dc, Num(hi), 4, T - 6, pal.muted, UiFont(8));
      Text(dc, Num(lo), 4, sz.y - B - 10, pal.muted, UiFont(8));
      dc.SetPen(wxPen(pal.accent, 2));
      for(std::size_t i = 1; i < pts_.size(); i++) dc.DrawLine(X(i - 1), Y(pts_[i - 1]), X(i), Y(pts_[i]));
    });
  }
  void Set(std::vector<double> p) {
    pts_ = std::move(p);
    Refresh();
  }

private:
  std::vector<double> pts_;
};

class PortfolioFrame : public wxFrame {
public:
  PortfolioFrame() : wxFrame(nullptr, wxID_ANY, "OOA Portfolio and P&L (virtual)"), api_(options.port), timer_(this) {
    SetOoaIcons(this);
    AddOoaHelpMenu(this);
    SetBackgroundColour(pal.bg);
    wxPanel *root = new wxPanel(this);
    wxBoxSizer *rs = new wxBoxSizer(wxVERTICAL);
    cards_ = new CardsPanel(root);
    rs->Add(cards_, 0, wxEXPAND);
    wxNotebook *nb = new wxNotebook(root, wxID_ANY);
    greeks_ = new wxListCtrl(nb, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT);
    ListColumns(greeks_, {{"Instrument", 200}, {"Qty", 60}, {"IV", 70}, {"Delta", 90}, {"Gamma", 90}, {"Theta/day", 90}, {"Vega/pt", 90},
                          {"Mark", 80}, {"Value", 100}, {"Unrealized", 100}});
    wxPanel *dp = new wxPanel(nb);
    wxBoxSizer *ds = new wxBoxSizer(wxVERTICAL);
    equity_ = new EquityPanel(dp);
    days_ = new wxListCtrl(dp, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT);
    ListColumns(days_, {{"Date", 110}, {"Equity", 110}, {"Day P&L", 100}, {"Realized", 100}, {"Unrealized", 100}, {"Fees", 80}});
    ds->Add(equity_, 0, wxEXPAND | wxALL, 4);
    ds->Add(days_, 1, wxEXPAND);
    dp->SetSizer(ds);
    attrib_ = new wxListCtrl(nb, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT);
    ListColumns(attrib_, {{"Instrument", 200}, {"Total", 90}, {"Delta", 90}, {"Gamma", 90}, {"Vega", 90}, {"Theta", 90}, {"Other", 80}, {"Residual", 80}});
    payoff_ = new PayoffPanel(nb);
    nb->AddPage(greeks_, "Positions and Greeks");
    nb->AddPage(dp, "Daily P&&L");
    nb->AddPage(attrib_, "Attribution since the close");
    nb->AddPage(payoff_, "Book payoff");
    rs->Add(nb, 1, wxEXPAND | wxALL, 4);
    root->SetSizer(rs);
    Bind(wxEVT_TIMER, [this](wxTimerEvent &e) {
      if(e.GetTimer().GetId() != timer_.GetId()) {
        e.Skip();
        return;
      }
      Load();
    });
    timer_.Start(3000);
    OpenSize(this, wxSize(1150, 720));
    Load();
  }
  bool HasData() const { return loaded_; }

private:
  void Load() {
    ojson a, g, pos, h, at, pf;
    std::string err;
    if(!api_.Get("/api/account", a, &err)) {
      cards_->Set(ojson(), ojson(), "ooa engine: " + err + " (start one: automate/ooa_engine.sh demo)");
      return;
    }
    api_.Get("/api/greeks", g);
    api_.Get("/api/positions", pos);
    cards_->Set(a, g.contains("total") ? g["total"] : ojson::object(), "");
    std::vector<std::vector<std::string>> rows;
    if(g.contains("positions"))
      for(const ojson &p : g["positions"]) {
        std::string inst = JS(p, "instrument"), mark = "-", value = "-", unr = "-";
        for(const ojson &v : pos)
          if(JS(v, "instrument") == inst) {
            mark = JMoney(v, "mark");
            value = JMoney(v, "market_value");
            unr = JMoney(v, "unrealized");
          }
        rows.push_back({inst, Num(JD(p, "qty"), 0), JD(p, "iv") > 0 ? Num(JD(p, "iv") * 100, 1) + "%" : "-", Num(JD(p, "delta"), 1),
                        Num(JD(p, "gamma"), 3), Num(JD(p, "theta")), Num(JD(p, "vega")), mark, value, unr});
      }
    if(g.contains("total")) {
      const ojson &t = g["total"];
      rows.push_back({"Book", "", "", Num(JD(t, "delta"), 1), Num(JD(t, "gamma"), 3), Num(JD(t, "theta")), Num(JD(t, "vega")), "", JMoney(a, "market_value"),
                      JMoney(a, "unrealized")});
    }
    ListFill(greeks_, rows);
    rows.clear();
    std::vector<double> eq;
    if(api_.Get("/api/history", h)) {
      double prev = 0;
      bool first = true;
      for(const ojson &d : h) {
        double e = JD(d, "equity");
        eq.push_back(e);
        rows.push_back({JS(d, "date"), Num(e), first ? "-" : Num(e - prev), JMoney(d, "realized"), JMoney(d, "unrealized"), JMoney(d, "fees")});
        prev = e;
        first = false;
      }
      std::reverse(rows.begin(), rows.end());
    }
    ListFill(days_, rows);
    equity_->Set(eq);
    rows.clear();
    if(api_.Get("/api/attribution", at)) {
      for(const ojson &p : at["positions"])
        rows.push_back({JS(p, "instrument"), Num(JD(p, "total")), Num(JD(p, "delta")), Num(JD(p, "gamma")), Num(JD(p, "vega")), Num(JD(p, "theta")),
                        Num(JD(p, "other")), Num(JD(p, "residual"))});
      const ojson &t = at["total"];
      if(!at["positions"].empty())
        rows.push_back({"Book (since " + JS(at, "since") + ")", Num(JD(t, "total")), Num(JD(t, "delta")), Num(JD(t, "gamma")), Num(JD(t, "vega")),
                        Num(JD(t, "theta")), Num(JD(t, "other")), Num(JD(t, "residual"))});
    }
    ListFill(attrib_, rows);
    if(api_.Get("/api/payoff", pf) && pf.contains("curve")) {
      std::vector<std::pair<double, double>> c;
      for(const ojson &p : pf["curve"]) c.emplace_back(p[0].get<double>(), p[1].get<double>());
      double spot = 0;
      if(g.contains("positions") && !g["positions"].empty()) spot = JD(g["positions"][0], "spot");
      payoff_->SetCurve(c, spot, "Book payoff at " + JS(pf, "horizon") + " (max loss " + (pf.value("unbounded_loss", false) ? std::string("unlimited") : Num(JD(pf, "max_loss"))) + ")");
    } else {
      payoff_->Clear();
    }
    loaded_ = true;
  }

  ApiClient api_;
  wxTimer timer_;
  CardsPanel *cards_;
  EquityPanel *equity_;
  wxListCtrl *greeks_, *days_, *attrib_;
  PayoffPanel *payoff_;
  bool loaded_ = false;
};

}  // namespace

class PortfolioApp : public wxApp {
public:
  bool OnInit() override {
    SetAppName("ooa_portfolio");
    pal.Load();
    PortfolioFrame *f = new PortfolioFrame();
    f->Show();
    if(!options.snapshot.empty()) ArmSnapshot(f, options.snapshot, options.snapshot_delay_ms, [f] { return f->HasData(); });
    return true;
  }
};

wxIMPLEMENT_APP_NO_MAIN(PortfolioApp);

int main(int argc, char **argv) {
  int code = 0;
  if(!options.Parse(argc, argv, "ooa_portfolio", "OOA Portfolio and P&L: positions, Greeks, daily P&L, attribution", code)) return code;
  int one = 1;
  return wxEntry(one, argv);
}
