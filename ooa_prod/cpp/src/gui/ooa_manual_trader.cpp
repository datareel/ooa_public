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
// ooa_manual_trader: the OOA manual trading window (wxWidgets, like osa_prod's osa_manual_trade). Virtual only:
// every order goes to the ooa engine's API (POST /api/preview, /api/order, /api/cancel, /api/replace), so it
// passes the same checks, fill simulator and journal as the CLI and the strategies.
//
//   chain       an underlying's contracts for one expiry: bid / ask / size / volume / OI / IV / delta for calls and
//               puts around the strike; click a bid to sell, an ask to buy (adds a leg to the ticket: BTO / STO, or
//               BTC / STC against a position)
//   ticket      the legs, quantity, type (market, limit, stop, stop limit), limit / stop, DAY / GTC, templates
//               (vertical, straddle, strangle, iron condor, calendar at the selected strike); Preview shows the
//               estimated fills at bid / ask, fees, buying power and margin before / after, the book's Greeks
//               after the trade, max profit / loss and breakevens and the payoff at expiry; Submit asks to confirm
//   below       working orders (cancel, modify), positions (close), the activity log; the account across the top
//
//   ooa_manual_trader [--port=N] [--underlying=T] [--snapshot=FILE]
// ----------------------------------------------------------- //
#include <wx/wx.h>
#include <wx/listctrl.h>
#include <wx/notebook.h>
#include <wx/spinctrl.h>
#include <wx/splitter.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <set>

#include "gui_common.h"
#include "view_common.h"

using namespace osamon;
using namespace ooagui;

namespace {

WindowOptions options;

struct TicketLeg {
  std::string symbol;   // compact OCC
  std::string intent;   // BTO STO BTC STC
  int ratio = 1;
};

// Chain row: one strike, its call and put quotes
struct ChainRow {
  double strike = 0;
  ojson call, put;
};

const char *kCols[] = {"C bid", "C ask", "C size", "C vol", "C OI", "C IV", "C delta", "Strike",
                       "P bid", "P ask", "P size", "P vol", "P OI", "P IV", "P delta"};
const int COL_C_BID = 0, COL_C_ASK = 1, COL_STRIKE = 7, COL_P_BID = 8, COL_P_ASK = 9;

std::string iv_text(const ojson &q) { return q.is_object() && q.contains("iv") && q["iv"].is_number() ? Num(q["iv"].get<double>() * 100, 1) + "%" : "-"; }
std::string delta_text(const ojson &q) { return q.is_object() && q.contains("delta") && q["delta"].is_number() ? Num(q["delta"].get<double>(), 2) : "-"; }
std::string count_text(const ojson &q, const char *k) {
  if(!q.is_object() || !q.contains(k) || !q[k].is_number()) return "-";
  long long v = q[k].get<long long>();
  return v < 0 ? "-" : Num((double)v, 0);
}

class TraderFrame : public wxFrame {
public:
  TraderFrame() : wxFrame(nullptr, wxID_ANY, "OOA Manual Trader (virtual)"), api_(options.port), timer_(this) {
    SetOoaIcons(this);
    AddOoaHelpMenu(this);
    SetBackgroundColour(pal.bg);
    wxPanel *root = new wxPanel(this);
    wxBoxSizer *rs = new wxBoxSizer(wxVERTICAL);
    account_ = new wxStaticText(root, wxID_ANY, "connecting to the ooa engine...");
    account_->SetFont(UiFont(10, true));
    wxBoxSizer *top_bar = new wxBoxSizer(wxHORIZONTAL);
    top_bar->Add(account_, 1, wxALIGN_CENTER_VERTICAL);
    AddBrokerHaltButton(root, top_bar);
    rs->Add(top_bar, 0, wxALL | wxEXPAND, 6);

    wxSplitterWindow *vsplit = new wxSplitterWindow(root, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE);
    wxSplitterWindow *top = new wxSplitterWindow(vsplit, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE);

    // ---- the chain ----
    wxPanel *cp = new wxPanel(top);
    wxBoxSizer *cs = new wxBoxSizer(wxVERTICAL);
    wxBoxSizer *bar = new wxBoxSizer(wxHORIZONTAL);
    bar->Add(new wxStaticText(cp, wxID_ANY, "Underlying"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    und_ = new wxTextCtrl(cp, wxID_ANY, options.underlying, wxDefaultPosition, wxSize(90, -1), wxTE_PROCESS_ENTER);
    bar->Add(und_, 0, wxRIGHT, 8);
    bar->Add(new wxStaticText(cp, wxID_ANY, "Expiry"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    exp_ = new wxChoice(cp, wxID_ANY);
    bar->Add(exp_, 0, wxRIGHT, 8);
    spot_ = new wxStaticText(cp, wxID_ANY, "");
    bar->Add(spot_, 0, wxALIGN_CENTER_VERTICAL);
    cs->Add(bar, 0, wxALL, 4);
    chain_ = new wxListCtrl(cp, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
    std::vector<std::pair<std::string, int>> cols;
    for(int i = 0; i < 15; i++) cols.push_back({kCols[i], i == COL_STRIKE ? 70 : 58});
    ListColumns(chain_, cols);
    cs->Add(chain_, 1, wxEXPAND | wxLEFT | wxRIGHT, 4);
    wxStaticText *hint = new wxStaticText(cp, wxID_ANY, "Click a bid to sell, an ask to buy: it becomes a leg of the ticket.");
    hint->SetForegroundColour(pal.muted);
    cs->Add(hint, 0, wxALL, 4);
    cp->SetSizer(cs);

    // ---- the ticket ----
    wxPanel *tp = new wxPanel(top);
    wxBoxSizer *ts = new wxBoxSizer(wxVERTICAL);
    legs_ = new wxListCtrl(tp, wxID_ANY, wxDefaultPosition, wxSize(-1, 96), wxLC_REPORT | wxLC_SINGLE_SEL);
    ListColumns(legs_, {{"Leg", 210}, {"<Intent", 60}, {"Ratio", 50}});
    ts->Add(new wxStaticText(tp, wxID_ANY, "Ticket"), 0, wxLEFT | wxTOP, 4);
    ts->Add(legs_, 0, wxEXPAND | wxALL, 4);
    wxBoxSizer *lb = new wxBoxSizer(wxHORIZONTAL);
    wxButton *flip = new wxButton(tp, wxID_ANY, "Flip side");
    wxButton *remove = new wxButton(tp, wxID_ANY, "Remove leg");
    wxButton *clear = new wxButton(tp, wxID_ANY, "Clear");
    lb->Add(flip, 0, wxRIGHT, 4);
    lb->Add(remove, 0, wxRIGHT, 4);
    lb->Add(clear, 0);
    ts->Add(lb, 0, wxLEFT | wxRIGHT, 4);
    wxBoxSizer *tb = new wxBoxSizer(wxHORIZONTAL);
    template_ = new wxChoice(tp, wxID_ANY);
    for(const char *t : {"Vertical call (bull)", "Vertical put (bear)", "Long straddle", "Short straddle", "Long strangle",
                         "Short strangle", "Iron condor", "Calendar (call)"})
      template_->Append(t);
    template_->SetSelection(0);
    wxButton *build = new wxButton(tp, wxID_ANY, "Build at selected strike");
    tb->Add(template_, 0, wxRIGHT, 4);
    tb->Add(build, 0);
    ts->Add(tb, 0, wxALL, 4);
    wxFlexGridSizer *fg = new wxFlexGridSizer(4, 4, 6);
    qty_ = new wxSpinCtrl(tp, wxID_ANY, "1", wxDefaultPosition, wxSize(80, -1), wxSP_ARROW_KEYS, 1, 10000, 1);
    type_ = new wxChoice(tp, wxID_ANY);
    for(const char *t : {"market", "limit", "stop", "stop_limit"}) type_->Append(t);
    type_->SetSelection(1);
    limit_ = new wxTextCtrl(tp, wxID_ANY, "", wxDefaultPosition, wxSize(80, -1));
    stop_ = new wxTextCtrl(tp, wxID_ANY, "", wxDefaultPosition, wxSize(80, -1));
    tif_ = new wxChoice(tp, wxID_ANY);
    tif_->Append("DAY");
    tif_->Append("GTC");
    tif_->SetSelection(0);
    fg->Add(new wxStaticText(tp, wxID_ANY, "Quantity"), 0, wxALIGN_CENTER_VERTICAL);
    fg->Add(qty_);
    fg->Add(new wxStaticText(tp, wxID_ANY, "Type"), 0, wxALIGN_CENTER_VERTICAL);
    fg->Add(type_);
    fg->Add(new wxStaticText(tp, wxID_ANY, "Limit (net: debit +, credit -)"), 0, wxALIGN_CENTER_VERTICAL);
    fg->Add(limit_);
    fg->Add(new wxStaticText(tp, wxID_ANY, "Stop"), 0, wxALIGN_CENTER_VERTICAL);
    fg->Add(stop_);
    fg->Add(new wxStaticText(tp, wxID_ANY, "Time in force"), 0, wxALIGN_CENTER_VERTICAL);
    fg->Add(tif_);
    ts->Add(fg, 0, wxALL, 4);
    wxBoxSizer *pb = new wxBoxSizer(wxHORIZONTAL);
    wxButton *preview = new wxButton(tp, wxID_ANY, "Preview");
    submit_ = new wxButton(tp, wxID_ANY, "Submit...");
    submit_->Disable();
    pb->Add(preview, 0, wxRIGHT, 6);
    pb->Add(submit_, 0);
    ts->Add(pb, 0, wxALL, 4);
    preview_ = new wxTextCtrl(tp, wxID_ANY, "", wxDefaultPosition, wxSize(-1, 128), wxTE_MULTILINE | wxTE_READONLY | wxTE_DONTWRAP);
    preview_->SetFont(wxFont(9, wxFONTFAMILY_TELETYPE, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL));
    ts->Add(preview_, 0, wxEXPAND | wxALL, 4);
    payoff_ = new PayoffPanel(tp);
    ts->Add(payoff_, 1, wxEXPAND | wxALL, 4);
    tp->SetSizer(ts);
    top->SplitVertically(cp, tp, 900);
    top->SetMinimumPaneSize(300);

    // ---- working orders, positions, activity ----
    wxNotebook *nb = new wxNotebook(vsplit, wxID_ANY);
    wxPanel *wp = new wxPanel(nb);
    wxBoxSizer *ws = new wxBoxSizer(wxVERTICAL);
    working_ = new wxListCtrl(wp, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
    ListColumns(working_, {{"#", 50}, {"<Symbol", 200}, {"<Intent", 70}, {"<Type", 90}, {"<TIF", 50}, {"Qty", 50}, {"Filled", 60}, {"<State", 120}});
    ws->Add(working_, 1, wxEXPAND);
    wxBoxSizer *wb = new wxBoxSizer(wxHORIZONTAL);
    wxButton *cancel = new wxButton(wp, wxID_ANY, "Cancel order");
    wxButton *modify = new wxButton(wp, wxID_ANY, "Modify...");
    wb->Add(cancel, 0, wxRIGHT, 4);
    wb->Add(modify, 0);
    ws->Add(wb, 0, wxALL, 4);
    wp->SetSizer(ws);
    wxPanel *pp = new wxPanel(nb);
    wxBoxSizer *ps = new wxBoxSizer(wxVERTICAL);
    positions_ = new wxListCtrl(pp, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
    ListColumns(positions_, {{"Instrument", 200}, {"Qty", 60}, {"Basis", 100}, {"Mark", 80}, {"<Source", 60}, {"Value", 100}, {"Unrealized", 100}});
    ps->Add(positions_, 1, wxEXPAND);
    wxButton *close = new wxButton(pp, wxID_ANY, "Close position (to ticket)");
    ps->Add(close, 0, wxALL, 4);
    pp->SetSizer(ps);
    activity_ = new wxListCtrl(nb, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
    ListColumns(activity_, {{"Time (ET)", 150}, {"<Event", 110}, {"<Detail", 700}});
    nb->AddPage(wp, "Working orders");
    nb->AddPage(pp, "Positions");
    nb->AddPage(activity_, "Activity");
    vsplit->SplitHorizontally(top, nb, -240);   // the lists below keep 240 pixels; the chain and ticket the rest
    vsplit->SetSashGravity(1.0);
    vsplit->SetMinimumPaneSize(120);
    rs->Add(vsplit, 1, wxEXPAND);
    root->SetSizer(rs);

    // ---- events ----
    und_->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent &) { LoadChain(true); });
    exp_->Bind(wxEVT_CHOICE, [this](wxCommandEvent &) { FillChain(); });
    chain_->Bind(wxEVT_LEFT_DOWN, &TraderFrame::OnChainClick, this);
    flip->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
      long i = ListSelected(legs_);
      if(i < 0 || i >= (long)ticket_.size()) return;
      std::string &in = ticket_[i].intent;
      in = in == "BTO" ? "STO" : in == "STO" ? "BTO" : in == "BTC" ? "STC" : "BTC";
      TicketChanged();
    });
    remove->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
      long i = ListSelected(legs_);
      if(i >= 0 && i < (long)ticket_.size()) ticket_.erase(ticket_.begin() + i);
      TicketChanged();
    });
    clear->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
      ticket_.clear();
      TicketChanged();
    });
    build->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { BuildTemplate(); });
    preview->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { Preview(); });
    submit_->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { Submit(); });
    for(wxWindow *w : std::vector<wxWindow *>{qty_, limit_, stop_})
      w->Bind(wxEVT_TEXT, [this](wxCommandEvent &e) { submit_->Disable(); e.Skip(); });
    type_->Bind(wxEVT_CHOICE, [this](wxCommandEvent &) { submit_->Disable(); });
    tif_->Bind(wxEVT_CHOICE, [this](wxCommandEvent &) { submit_->Disable(); });
    cancel->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { CancelSelected(); });
    modify->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { ModifySelected(); });
    close->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { CloseSelected(); });
    Bind(wxEVT_TIMER, [this](wxTimerEvent &e) {
      if(e.GetTimer().GetId() != timer_.GetId()) {
        e.Skip();
        return;
      }
      Refresh2();
    });
    timer_.Start(2000);
    OpenSize(this, wxSize(1500, 960));
    Refresh2();
    if(!options.underlying.empty()) LoadChain(true);
  }

  bool HasData() const { return have_account_ && (options.underlying.empty() || chain_->GetItemCount() > 0); }
  bool DemoDone() const { return demo_done_; }

  // For the snapshot: a sample ticket previewed
  void DemoTicket() {
    if(rows_.empty() || demo_done_) return;
    demo_done_ = true;
    std::size_t mid = rows_.size() / 2;
    chain_->SetItemState(mid, wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED);
    template_->SetSelection(0);
    BuildTemplate();
    limit_->SetValue("");
    type_->SetSelection(0);
    Preview();
  }

private:
  // ---- data ----
  void Refresh2() {
    ojson a, ords, pos, act;
    std::string err;
    if(!api_.Get("/api/account", a, &err)) {
      account_->SetLabel("ooa engine: " + err + "  (start one: automate/ooa_engine.sh demo)");
      account_->SetForegroundColour(pal.down);
      have_account_ = false;
      return;
    }
    have_account_ = true;
    account_->SetForegroundColour(pal.text);
    std::string line = "Equity " + JMoney(a, "equity") + "   Cash " + JMoney(a, "cash") + "   Buying power " + JMoney(a, "buying_power") +
                       "   Realized " + JMoney(a, "realized") + "   Unrealized " + JMoney(a, "unrealized") + "   Fees " + JMoney(a, "fees");
    if(JS(a, "account") == "\"margin\"" || JS(a, "account") == "margin")
      line += "   Initial req " + JMoney(a, "initial_requirement") + "   Excess " + JMoney(a, "excess") + (a.value("margin_call", false) ? "   MARGIN CALL" : "");
    line += "   (" + JS(a, "account") + " account, virtual)";
    account_->SetLabel(wxString::FromUTF8(line));
    if(api_.Get("/api/orders", ords)) {
      std::vector<std::vector<std::string>> rows;
      for(auto it = ords.rbegin(); it != ords.rend(); ++it) {
        const ojson &o = *it;
        std::string st = JS(o, "state");
        if(st != "accepted" && st != "partially_filled") continue;
        rows.push_back({JS(o, "order_id"), JS(o, "symbol"), JS(o, "intent"), JS(o, "type"), JS(o, "tif"), JS(o, "qty"), JS(o, "filled"), st});
      }
      ListFill(working_, rows);
    }
    if(api_.Get("/api/positions", pos)) {
      std::vector<std::vector<std::string>> rows;
      positions_json_ = pos;
      for(const ojson &p : pos)
        rows.push_back({JS(p, "instrument"), JS(p, "qty"), JMoney(p, "basis"), JMoney(p, "mark"), JS(p, "mark_source"), JMoney(p, "market_value"), JMoney(p, "unrealized")});
      ListFill(positions_, rows);
    }
    if(api_.Get("/api/activity", act)) {
      std::vector<std::vector<std::string>> rows;
      for(auto it = act.rbegin(); it != act.rend() && rows.size() < 200; ++it) {
        const ojson &e = *it;
        std::string ev = JS(e, "event");
        if(ev == "end_of_day" || ev == "snapshot") continue;
        std::string detail;
        for(const char *k : {"order_id", "symbol", "intent", "qty", "price", "net", "fee", "realized", "state", "reason"})
          if(e.contains(k)) detail += std::string(k) + " " + JS(e, k) + "  ";
        rows.push_back({JS(e, "time"), ev, detail});
      }
      ListFill(activity_, rows);
    }
    if(++ticks_ % 3 == 0) LoadChain(false);
  }

  void LoadChain(bool reset_expiry) {
    std::string u = und_->GetValue().Upper().ToStdString();
    if(u.empty()) return;
    ojson c;
    std::string err;
    if(!api_.Get("/api/chain?underlying=" + u, c, &err)) {
      spot_->SetLabel(wxString::FromUTF8(err));
      return;
    }
    chain_json_ = c;
    spot_value_ = JD(c, "spot");
    spot_->SetLabel(c["spot"].is_number() ? "spot " + Num(spot_value_) : "no price yet");
    std::set<std::string> exps;
    for(const ojson &q : c["contracts"]) exps.insert(JS(q, "expiry"));
    wxString keep = exp_->GetStringSelection();
    std::vector<std::string> list(exps.begin(), exps.end());
    bool changed = (int)list.size() != (int)exp_->GetCount();
    for(std::size_t i = 0; !changed && i < list.size(); i++) changed = exp_->GetString(i) != list[i];
    if(changed) {
      exp_->Clear();
      for(const auto &e : list) exp_->Append(e);
    }
    if(reset_expiry || exp_->GetSelection() < 0) {
      // The first expiry more than two days out, else the first
      int pick = 0;
      for(std::size_t i = 0; i < list.size(); i++)
        if(i + 1 < list.size()) { pick = (int)i; break; }
      if(!list.empty()) exp_->SetSelection(reset_expiry && list.size() > 1 ? 1 : pick);
    } else if(!keep.empty()) {
      exp_->SetStringSelection(keep);
    }
    FillChain();
  }

  void FillChain() {
    std::string e = exp_->GetStringSelection().ToStdString();
    std::map<double, ChainRow> by;
    if(chain_json_.contains("contracts"))
      for(const ojson &q : chain_json_["contracts"]) {
        if(JS(q, "expiry") != e) continue;
        ChainRow &r = by[JD(q, "strike")];
        r.strike = JD(q, "strike");
        (JS(q, "right") == "C" ? r.call : r.put) = q;
      }
    rows_.clear();
    std::vector<std::vector<std::string>> rows;
    for(auto &kv : by) {
      rows_.push_back(kv.second);
      const ojson &c = kv.second.call, &p = kv.second.put;
      auto side = [&](const ojson &q, std::vector<std::string> &out) {
        out.push_back(JMoney(q, "bid"));
        out.push_back(JMoney(q, "ask"));
        out.push_back(q.is_object() ? count_text(q, "bid_size") + "x" + count_text(q, "ask_size") : "-");
        out.push_back(count_text(q, "volume"));
        out.push_back(count_text(q, "open_interest"));
        out.push_back(iv_text(q));
        out.push_back(delta_text(q));
      };
      std::vector<std::string> row;
      side(c, row);
      row.push_back(Num(kv.first));
      side(p, row);
      rows.push_back(row);
    }
    ListFill(chain_, rows);
  }

  // ---- the ticket ----
  std::string intent_for(const std::string &symbol, bool buy) const {
    long long pos = 0;
    for(const ojson &p : positions_json_)
      if(JS(p, "instrument") == "O:" + symbol) pos = p.value("qty", 0LL);
    if(buy) return pos < 0 ? "BTC" : "BTO";
    return pos > 0 ? "STC" : "STO";
  }

  void OnChainClick(wxMouseEvent &ev) {
    ev.Skip();
    int flags = 0;
    long col = -1;
    long row = chain_->HitTest(ev.GetPosition(), flags, &col);
    if(row < 0 || row >= (long)rows_.size()) return;
    const ChainRow &r = rows_[row];
    const ojson *q = nullptr;
    bool buy = false;
    if(col == COL_C_BID || col == COL_C_ASK) {
      q = &r.call;
      buy = col == COL_C_ASK;
    } else if(col == COL_P_BID || col == COL_P_ASK) {
      q = &r.put;
      buy = col == COL_P_ASK;
    }
    if(!q || !q->is_object()) return;
    AddLeg(JS(*q, "symbol"), intent_for(JS(*q, "symbol"), buy));
    // A single leg: limit at the price clicked
    if(ticket_.size() == 1) limit_->SetValue(JMoney(*q, buy ? "ask" : "bid"));
  }

  void AddLeg(const std::string &symbol, const std::string &intent) {
    for(TicketLeg &l : ticket_)
      if(l.symbol == symbol && l.intent == intent) {
        l.ratio++;
        TicketChanged();
        return;
      }
    ticket_.push_back({symbol, intent, 1});
    TicketChanged();
  }

  void TicketChanged() {
    std::vector<std::vector<std::string>> rows;
    for(const TicketLeg &l : ticket_) rows.push_back({l.symbol, l.intent, std::to_string(l.ratio)});
    ListFill(legs_, rows);
    legs_->Refresh();
    submit_->Disable();
  }

  // The contract of a row/side: symbol or ""
  std::string sym(std::size_t row, bool call) const {
    if(row >= rows_.size()) return "";
    const ojson &q = call ? rows_[row].call : rows_[row].put;
    return q.is_object() ? JS(q, "symbol") : "";
  }

  void BuildTemplate() {
    long row = ListSelected(chain_);
    if(row < 0 || rows_.empty()) {
      Tell(this, "Template", "Select a strike in the chain first.");
      return;
    }
    std::size_t r = (std::size_t)row, up = std::min(r + 1, rows_.size() - 1), dn = r > 0 ? r - 1 : 0;
    std::size_t up2 = std::min(r + 2, rows_.size() - 1), dn2 = r > 1 ? r - 2 : 0;
    ticket_.clear();
    switch(template_->GetSelection()) {
    case 0: ticket_ = {{sym(r, true), "BTO", 1}, {sym(up, true), "STO", 1}}; break;     // bull call spread
    case 1: ticket_ = {{sym(r, false), "BTO", 1}, {sym(dn, false), "STO", 1}}; break;   // bear put spread
    case 2: ticket_ = {{sym(r, true), "BTO", 1}, {sym(r, false), "BTO", 1}}; break;
    case 3: ticket_ = {{sym(r, true), "STO", 1}, {sym(r, false), "STO", 1}}; break;
    case 4: ticket_ = {{sym(up, true), "BTO", 1}, {sym(dn, false), "BTO", 1}}; break;
    case 5: ticket_ = {{sym(up, true), "STO", 1}, {sym(dn, false), "STO", 1}}; break;
    case 6: ticket_ = {{sym(dn2, false), "BTO", 1}, {sym(dn, false), "STO", 1}, {sym(up, true), "STO", 1}, {sym(up2, true), "BTO", 1}}; break;
    case 7: {   // sell this expiry, buy the next one at the same strike
      int e = exp_->GetSelection();
      if(e < 0 || e + 1 >= (int)exp_->GetCount()) {
        Tell(this, "Calendar", "A calendar needs a later expiry in the chain.");
        return;
      }
      std::string near = sym(r, true);
      std::string far_exp = exp_->GetString(e + 1).ToStdString();
      std::string far;
      for(const ojson &q : chain_json_["contracts"])
        if(JS(q, "expiry") == far_exp && JS(q, "right") == "C" && std::fabs(JD(q, "strike") - rows_[r].strike) < 1e-9) far = JS(q, "symbol");
      if(far.empty()) {
        Tell(this, "Calendar", "No call at this strike in " + far_exp + ".");
        return;
      }
      ticket_ = {{far, "BTO", 1}, {near, "STO", 1}};
      break;
    }
    }
    ticket_.erase(std::remove_if(ticket_.begin(), ticket_.end(), [](const TicketLeg &l) { return l.symbol.empty(); }), ticket_.end());
    limit_->SetValue("");
    type_->SetSelection(0);
    TicketChanged();
  }

  bool TicketJson(ojson &o) {
    if(ticket_.empty()) {
      Tell(this, "Ticket", "Add a leg from the chain (click a bid or an ask) or build a template.");
      return false;
    }
    o = ojson::object();
    o["qty"] = qty_->GetValue();
    o["type"] = type_->GetStringSelection().ToStdString();
    o["tif"] = tif_->GetStringSelection().ToStdString();
    o["tag"] = "manual";
    o["decision"] = {{"source", "ooa_manual_trader"}};
    std::string lim = limit_->GetValue().Trim().Trim(false).ToStdString(), st = stop_->GetValue().Trim().Trim(false).ToStdString();
    std::string type = o["type"];
    if((type == "limit" || type == "stop_limit") && lim.empty()) {
      Tell(this, "Ticket", "A limit order needs a limit price (for a combo: the net, debit positive, credit negative).");
      return false;
    }
    if((type == "stop" || type == "stop_limit") && st.empty()) {
      Tell(this, "Ticket", "A stop order needs a stop price.");
      return false;
    }
    if(!lim.empty() && type != "market" && type != "stop") o["limit"] = lim;
    if(!st.empty() && (type == "stop" || type == "stop_limit")) o["stop"] = st;
    if(ticket_.size() == 1 && ticket_[0].ratio == 1) {
      o["intent"] = ticket_[0].intent;
      o["symbol"] = ticket_[0].symbol;
    } else {
      o["legs"] = ojson::array();
      for(const TicketLeg &l : ticket_) o["legs"].push_back({{"intent", l.intent}, {"symbol", l.symbol}, {"ratio", l.ratio}});
    }
    return true;
  }

  void Preview() {
    ojson o, r;
    if(!TicketJson(o)) return;
    int st = api_.Post("/api/preview", o, r);
    if(st != 200) {
      preview_->SetValue("Preview failed: " + (r.contains("error") ? JS(r, "error") : "HTTP " + std::to_string(st)));
      submit_->Disable();
      return;
    }
    std::string t;
    bool ok = r.value("ok", false);
    t += ok ? "Would be ACCEPTED (virtual)\n" : "Would be REJECTED: " + JS(r, "reason") + "\n";
    for(const ojson &l : r["legs"])
      t += "  " + JS(l, "intent") + " " + JS(l, "qty") + " " + JS(l, "symbol") + " @ " + JMoney(l, "price") + "  (bid " + JMoney(l, "bid") + " / ask " + JMoney(l, "ask") + ")\n";
    t += "Net " + JMoney(r, "net") + " per share   fees " + JMoney(r, "fees") + "   cash change " + JMoney(r, "cash_change") + "\n";
    t += "Buying power " + JMoney(r, "buying_power_before") + " -> " + JMoney(r, "buying_power_after") + "   requirement " +
         JMoney(r, "requirement_before") + " -> " + JMoney(r, "requirement_after") + "\n";
    const ojson &ga = r["greeks_after"], &gb = r["greeks_before"];
    t += "Greeks after: delta " + Num(JD(ga, "delta"), 1) + " (was " + Num(JD(gb, "delta"), 1) + ")  gamma " + Num(JD(ga, "gamma"), 3) +
         "  theta/day " + Num(JD(ga, "theta")) + "  vega/pt " + Num(JD(ga, "vega")) + "\n";
    const ojson &pf = r["payoff"];
    t += "Max profit " + (pf.value("unbounded_profit", false) ? std::string("unlimited") : Num(JD(pf, "max_profit"))) + "   max loss " +
         (pf.value("unbounded_loss", false) ? std::string("UNLIMITED") : Num(JD(pf, "max_loss")));
    if(pf.contains("breakevens") && !pf["breakevens"].empty()) {
      t += "   breakevens";
      for(const ojson &b : pf["breakevens"]) t += " " + Num(b.get<double>());
    }
    preview_->SetValue(wxString::FromUTF8(t));
    std::vector<std::pair<double, double>> curve;
    if(pf.contains("curve"))
      for(const ojson &p : pf["curve"]) curve.emplace_back(p[0].get<double>(), p[1].get<double>());
    payoff_->SetCurve(curve, spot_value_, "Ticket payoff at its first expiry");
    previewed_ = o;
    submit_->Enable(ok);
  }

  void Submit() {
    ojson o;
    if(!TicketJson(o) || o != previewed_) {
      submit_->Disable();
      Tell(this, "Submit", "The ticket changed since its preview: preview it again.");
      return;
    }
    if(!Ask(this, "Submit virtual order", "Send this virtual order to the ooa engine?\n\n" + preview_->GetValue(), "Submit", "Cancel", MsgKind::info))
      return;
    ojson r;
    int st = api_.Post("/api/order", o, r);
    Tell(this, "Order", st == 200 ? "Order " + JS(r, "order_id") + ": " + JS(r, "state") : "Order not accepted: " + (JS(r, "reason").empty() ? JS(r, "error") : JS(r, "reason")),
         st == 200 ? MsgKind::info : MsgKind::warning);
    submit_->Disable();
    Refresh2();
  }

  long SelectedOrderId() {
    long i = ListSelected(working_);
    return i < 0 ? -1 : std::atol(working_->GetItemText(i, 0).ToStdString().c_str());
  }

  void CancelSelected() {
    long id = SelectedOrderId();
    if(id < 0) return;
    ojson r;
    api_.Post("/api/cancel", {{"order_id", id}}, r);
    Refresh2();
  }

  void ModifySelected() {
    long id = SelectedOrderId();
    if(id < 0) return;
    wxString lim = wxGetTextFromUser("New limit (blank = unchanged)", "Modify order " + std::to_string(id), "", this);
    wxString qty = wxGetTextFromUser("New total quantity (blank = unchanged)", "Modify order " + std::to_string(id), "", this);
    ojson body = {{"order_id", id}};
    if(!lim.Trim().empty()) body["limit"] = lim.ToStdString();
    if(!qty.Trim().empty()) body["qty"] = std::atoll(qty.ToStdString().c_str());
    ojson r;
    int st = api_.Post("/api/replace", body, r);
    Tell(this, "Modify", st == 200 ? "Replaced by order " + JS(r, "order_id") + " (" + JS(r, "state") + ")" : "Not replaced: " + JS(r, "reason") + JS(r, "error"),
         st == 200 ? MsgKind::info : MsgKind::warning);
    Refresh2();
  }

  void CloseSelected() {
    long i = ListSelected(positions_);
    if(i < 0) return;
    std::string inst = positions_->GetItemText(i, 0).ToStdString();
    long long q = std::atoll(positions_->GetItemText(i, 1).ToStdString().c_str());
    if(inst.rfind("O:", 0) != 0 || q == 0) {
      Tell(this, "Close", "Only option positions close from here.");
      return;
    }
    ticket_ = {{inst.substr(2), q > 0 ? "STC" : "BTC", 1}};
    qty_->SetValue((int)std::llabs(q));
    type_->SetSelection(0);
    limit_->SetValue("");
    TicketChanged();
    Preview();
  }

  ApiClient api_;
  wxTimer timer_;
  wxStaticText *account_, *spot_;
  wxTextCtrl *und_, *limit_, *stop_, *preview_;
  wxChoice *exp_, *template_, *type_, *tif_;
  wxListCtrl *chain_, *legs_, *working_, *positions_, *activity_;
  wxSpinCtrl *qty_;
  wxButton *submit_;
  PayoffPanel *payoff_;
  ojson chain_json_, positions_json_ = ojson::array(), previewed_;
  std::vector<ChainRow> rows_;
  std::vector<TicketLeg> ticket_;
  double spot_value_ = 0;
  bool have_account_ = false, demo_done_ = false;
  int ticks_ = 0;
};

}  // namespace

class TraderApp : public wxApp {
public:
  bool OnInit() override {
    SetAppName("ooa_manual_trader");   // its WM_CLASS
    pal.Load();
    TraderFrame *f = new TraderFrame();
    f->Show();
    if(!options.snapshot.empty()) {
      // A sample ticket (a bull call spread at the middle strike) previewed, then the picture on the next tick
      ArmSnapshot(f, options.snapshot, options.snapshot_delay_ms, [f] {
        if(!f->HasData()) return false;
        if(!f->DemoDone()) {
          f->DemoTicket();
          return false;
        }
        return true;
      });
    }
    return true;
  }
};

wxIMPLEMENT_APP_NO_MAIN(TraderApp);

int main(int argc, char **argv) {
  int code = 0;
  if(!options.Parse(argc, argv, "ooa_manual_trader", "OOA Manual Trader: virtual option orders through the ooa engine", code)) return code;
  int one = 1;   // the options are ours: wx sees only the program name
  return wxEntry(one, argv);
}
