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
// ooa_ai_traders: the AI options traders' window (virtual): the scoreboard (P&L, win rate, drawdown, fill cost, AI
// cost and net after it, runs, refused entries, status) and, for the selected trader, its decisions (each run's
// entries, accepted or refused by the risk gate and why) and its playbook. Kill writes the trader's KILL file (no
// runs, no new entries; open positions are still managed), Resume removes it: osa_prod's AI trader kill switch.
// Reads the traders' folders (automate/ooa_ai_traders.sh writes them), every 5 seconds.
//
//   ooa_ai_traders [--dir=DIR] [--snapshot=FILE]      DIR: default $OOA_DATA/traders (~/ooa_data/traders)
// ----------------------------------------------------------- //
#include <wx/wx.h>
#include <wx/listctrl.h>
#include <wx/splitter.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

#include "gui_common.h"
#include "json_writer.h"
#include "scoreboard.h"
#include "view_common.h"

using namespace osamon;
using namespace ooagui;
using ooa::TraderScore;
namespace fs = std::filesystem;

namespace {

std::string g_dir, g_snapshot;

class TradersFrame : public wxFrame {
public:
  TradersFrame() : wxFrame(nullptr, wxID_ANY, "OOA AI Traders (virtual)"), timer_(this) {
    SetOoaIcons(this);
    AddOoaHelpMenu(this);
    SetBackgroundColour(pal.bg);
    wxPanel *root = new wxPanel(this);
    wxBoxSizer *rs = new wxBoxSizer(wxVERTICAL);
    wxBoxSizer *bar = new wxBoxSizer(wxHORIZONTAL);
    title_ = new wxStaticText(root, wxID_ANY, "Scoreboard: " + g_dir);
    title_->SetFont(UiFont(10, true));
    bar->Add(title_, 1, wxALIGN_CENTER_VERTICAL);
    wxButton *kill = new wxButton(root, wxID_ANY, "Kill...");
    wxButton *resume = new wxButton(root, wxID_ANY, "Resume");
    wxButton *refresh = new wxButton(root, wxID_ANY, "Refresh");
    bar->Add(kill, 0, wxLEFT, 4);
    bar->Add(resume, 0, wxLEFT, 4);
    bar->Add(refresh, 0, wxLEFT, 4);
    AddBrokerHaltButton(root, bar);
    rs->Add(bar, 0, wxEXPAND | wxALL, 6);
    wxSplitterWindow *split = new wxSplitterWindow(root, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE);
    board_ = new wxListCtrl(split, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
    ListColumns(board_, {{"Trader", 170}, {"Equity", 100}, {"P&L", 90}, {"Win %", 70}, {"W/L", 60}, {"Max DD", 90}, {"Fill cost", 90},
                         {"AI cost", 80}, {"Net after AI", 100}, {"Runs", 60}, {"Refused", 70}, {"<Status", 220}});
    wxSplitterWindow *lower = new wxSplitterWindow(split, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE);
    decisions_ = new wxListCtrl(lower, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
    ListColumns(decisions_, {{"Time (ET)", 150}, {"Run", 50}, {"<Entry / exit", 420}, {"<Outcome", 110}, {"<Why / plan", 520}});
    playbook_ = new wxTextCtrl(lower, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxTE_MULTILINE | wxTE_READONLY);
    lower->SplitVertically(decisions_, playbook_, -320);
    lower->SetSashGravity(1.0);
    split->SplitHorizontally(board_, lower, 220);
    rs->Add(split, 1, wxEXPAND);
    root->SetSizer(rs);
    board_->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent &) { LoadTrader(); });
    refresh->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { Load(); });
    kill->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
      std::string t = Selected();
      if(t.empty()) return;
      wxString why = wxGetTextFromUser("Why (kept in its KILL file)", "Kill " + t, "stopped by hand", this);
      if(why.empty()) return;
      std::ofstream((fs::path(g_dir) / t / "KILL").string()) << why.ToStdString() << "\n";
      Load();
    });
    resume->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
      std::string t = Selected();
      if(t.empty()) return;
      std::error_code ec;
      fs::remove(fs::path(g_dir) / t / "KILL", ec);
      Load();
    });
    Bind(wxEVT_TIMER, [this](wxTimerEvent &e) {
      if(e.GetTimer().GetId() != timer_.GetId()) {
        e.Skip();
        return;
      }
      Load();
    });
    timer_.Start(5000);
    OpenSize(this, wxSize(1500, 820));
    Load();
    if(board_->GetItemCount() > 0) {
      // The best trader first selected
      board_->SetItemState(0, wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED);
      LoadTrader();
    }
  }
  bool HasData() const { return loaded_; }

private:
  std::string Selected() {
    long i = ListSelected(board_);
    return i < 0 ? "" : board_->GetItemText(i, 0).ToStdString();
  }

  void Load() {
    std::vector<TraderScore> rows = ooa::scoreboard(g_dir);
    std::sort(rows.begin(), rows.end(), [](const TraderScore &a, const TraderScore &b) { return a.net_after_ai > b.net_after_ai; });
    std::vector<std::vector<std::string>> out;
    for(const TraderScore &s : rows)
      out.push_back({s.name, Num(s.equity / 1e4), Num(s.pnl / 1e4), Num(s.win_rate, 1), std::to_string(s.wins) + "/" + std::to_string(s.losses),
                     Num(s.max_drawdown / 1e4), Num((s.spread_cost + s.fees) / 1e4), Num(s.ai_cost), Num(s.net_after_ai), std::to_string(s.runs),
                     std::to_string(s.refused), s.status});
    ListFill(board_, out);
    title_->SetLabel(wxString::FromUTF8("AI traders scoreboard (" + std::to_string(rows.size()) + " in " + g_dir + ")"));
    if(rows.empty()) title_->SetLabel(wxString::FromUTF8("No AI traders in " + g_dir + " yet: run automate/ooa_ai_traders.sh demo"));
    LoadTrader();
    loaded_ = true;
  }

  void LoadTrader() {
    std::string t = Selected();
    if(t.empty()) return;
    std::ifstream in((fs::path(g_dir) / t / "decisions.jsonl").string());
    std::string line;
    std::vector<std::vector<std::string>> rows;
    while(std::getline(in, line)) {
      ojson j = ojson::parse(line, nullptr, false);
      if(!j.is_object()) continue;
      std::string time = JS(j, "time"), run = JS(j, "run");
      if(j.contains("exit")) {
        rows.push_back({time, "", "exit of order " + JS(j, "entry_order") + ": " + JS(j, "exit"), JS(j, "state"), JS(j, "reason")});
        continue;
      }
      if(!j.value("ok", false)) {
        rows.push_back({time, run, "(no plan)", "model failed", JS(j, "why")});
        continue;
      }
      if(!j.contains("entries") || j["entries"].empty()) {
        rows.push_back({time, run, "(no entries)", "", JS(j, "plan_reason")});
        continue;
      }
      for(const ojson &e : j["entries"]) {
        std::string legs;
        if(e.contains("legs"))
          for(const ojson &l : e["legs"]) legs += (legs.empty() ? "" : " ") + JS(l, "intent") + " " + JS(l, "symbol");
        rows.push_back({time, run, JS(e, "qty") + "x " + legs, JS(e, "status"),
                        (JS(e, "why").empty() ? "" : JS(e, "why") + "  |  ") + JS(e, "reason")});
      }
    }
    std::reverse(rows.begin(), rows.end());
    if(rows.size() > 300) rows.resize(300);
    ListFill(decisions_, rows);
    std::ifstream pb((fs::path(g_dir) / t / "playbook.md").string());
    std::stringstream ss;
    ss << pb.rdbuf();
    std::string text = ss.str();
    playbook_->SetValue(wxString::FromUTF8("Playbook of " + t + ":\n\n" + (text.empty() ? "(none written yet)" : text)));
  }

  wxTimer timer_;
  wxStaticText *title_;
  wxListCtrl *board_, *decisions_;
  wxTextCtrl *playbook_;
  bool loaded_ = false;
};

}  // namespace

class TradersApp : public wxApp {
public:
  bool OnInit() override {
    SetAppName("ooa_ai_traders");
    pal.Load();
    TradersFrame *f = new TradersFrame();
    f->Show();
    if(!g_snapshot.empty()) ArmSnapshot(f, g_snapshot, 2500, [f] { return f->HasData(); });
    return true;
  }
};

wxIMPLEMENT_APP_NO_MAIN(TradersApp);

int main(int argc, char **argv) {
  const char *data = std::getenv("OOA_DATA");
  const char *home = std::getenv("HOME");
  g_dir = std::string(data && *data ? data : std::string(home ? home : "") + "/ooa_data") + "/traders";
  for(int i = 1; i < argc; i++) {
    std::string a = argv[i], v;
    auto eq = a.find('=');
    if(eq != std::string::npos) {
      v = a.substr(eq + 1);
      a.erase(eq);
    }
    if(a == "--dir") g_dir = v;
    else if(a == "--snapshot") g_snapshot = v;
    else if(a == "--help" || a == "-?") {
      std::cout << "OOA AI Traders: the AI options traders' scoreboard, decisions, playbooks and kill switch\n"
                   "Usage: ooa_ai_traders [--dir=DIR] [--snapshot=FILE]\n"
                   "  --dir=DIR         the traders' folders (default $OOA_DATA/traders)\n"
                   "  --snapshot=FILE   write the window to a PNG once it has its data, then exit\n";
      return 0;
    } else {
      std::cerr << "ERROR - Unknown argument " << argv[i] << "\n";
      return 1;
    }
  }
  int one = 1;
  return wxEntry(one, argv);
}
