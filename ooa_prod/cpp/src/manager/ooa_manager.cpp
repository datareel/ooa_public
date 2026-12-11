// ----------------------------------------------------------- //
// C++ Source Code File
// C++ Compiler Used: GNU
// Produced By: DataReel Software Development Team
// File Creation Date: 12/03/2026
// Date Last Modified: 12/03/2026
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
// ooa_manager: the OOA process manager (as OSA's and OCA's trader managers). It keeps the model cores host
// (automate/ooa_cores.sh host: live quotes, every enabled core, the website publisher beside it) running on market
// days inside its window, restarts it when it stops early, and stops it after the window. See docs/manager.md.
//
//   ooa_manager ensure            start the manager in the background unless it runs (cron, every minute)
//   ooa_manager start             the same, but says so when it already runs
//   ooa_manager stop              stop the manager (it stops the host first)
//   ooa_manager status [--json]   the manager, the host, the window and today's restarts
//   ooa_manager pause | resume    pause: the host is stopped and not started until resume
//   ooa_manager plan              today's window in ET and whether the host should run now
//   ooa_manager run               the manager in the foreground (what ensure starts)
//
// Files: config $OOA_DATA/etc/ooa_manager.json (written with the defaults on first use), state
// $OOA_DATA/var/ooa_manager/ (manager.pid, manager.lock, status.json, PAUSE), logs $OOA_DATA/logs/.
// ----------------------------------------------------------- //
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "calendar.h"
#include "clock.h"
#include "nlohmann/json.hpp"

namespace fs = std::filesystem;
using J = nlohmann::json;
using namespace ooa;

namespace {

volatile sig_atomic_t g_stop = 0;
void on_stop(int) { g_stop = 1; }

std::string env_or(const char *k, const std::string &d) {
  const char *v = std::getenv(k);
  return v && *v ? v : d;
}

struct Paths {
  std::string data, etc, var, logs, config, pidfile, lockfile, statusfile, pausefile, repo;
};

Paths paths(const char *argv0) {
  Paths p;
  p.data = env_or("OOA_DATA", env_or("HOME", ".") + "/ooa_data");
  p.etc = p.data + "/etc";
  p.var = p.data + "/var/ooa_manager";
  p.logs = p.data + "/logs";
  p.config = p.etc + "/ooa_manager.json";
  p.pidfile = p.var + "/manager.pid";
  p.lockfile = p.var + "/manager.lock";
  p.statusfile = p.var + "/status.json";
  p.pausefile = p.var + "/PAUSE";
  // The repository: OOA_REPO, else two levels up from cpp/bin/ooa_manager
  std::error_code ec;
  fs::path self = fs::canonical("/proc/self/exe", ec);
  if(ec) self = fs::absolute(argv0);
  p.repo = env_or("OOA_REPO", self.parent_path().parent_path().parent_path().string());
  return p;
}

// NYSE full-day closes (no options trading); edit "holidays" in the config to add years
const std::vector<std::string> kHolidays = {
    "2026-01-01", "2026-01-19", "2026-02-16", "2026-04-03", "2026-05-25", "2026-06-19", "2026-07-03",
    "2026-09-07", "2026-11-26", "2026-12-25", "2027-01-01", "2027-01-18", "2027-02-15", "2027-03-26",
    "2027-05-31", "2027-06-18", "2027-07-05", "2027-09-06", "2027-11-25", "2027-12-24"};

J default_config() {
  return J{{"comment", "OOA process manager (docs/manager.md). The cores host runs on market days from start to stop (US Eastern). "
                       "Which cores trade is the cores registry (ooa cores list): every enabled core, the production core posts to the website."},
           {"enabled", true},
           {"start", "09:30"},
           {"stop", "16:15"},
           {"check_seconds", 15},
           {"max_restarts_per_day", 6},
           {"restart_wait_seconds", 60},
           {"host_args", J::array()},
           {"holidays", kHolidays}};
}

J load_config(const Paths &p) {
  fs::create_directories(p.etc);
  std::ifstream in(p.config);
  if(!in) {
    std::ofstream o(p.config);
    o << default_config().dump(2) << "\n";
    return default_config();
  }
  J j = J::parse(in, nullptr, false);
  if(!j.is_object()) {
    std::cerr << "ooa_manager: " << p.config << " does not parse; using the defaults\n";
    return default_config();
  }
  J d = default_config();
  for(auto it = d.begin(); it != d.end(); ++it)
    if(!j.contains(it.key())) j[it.key()] = it.value();
  return j;
}

int hhmm(const std::string &s, int dflt) {
  int h = 0, m = 0;
  if(std::sscanf(s.c_str(), "%d:%d", &h, &m) != 2 || h < 0 || h > 23 || m < 0 || m > 59) return dflt;
  return h * 60 + m;
}

struct Plan {
  std::string date;
  int now_min = 0, start_min = 0, stop_min = 0;
  bool market_day = false, in_window = false, should_run = false;
  std::string why;
};

Plan plan_now(const J &cfg, bool paused) {
  Plan pl;
  int sod = 0;
  Date d = utc_to_eastern_date(SimClock::system_wall(), &sod);
  pl.date = date_text(d);
  pl.now_min = sod / 60;
  pl.start_min = hhmm(cfg.value("start", "09:30"), 9 * 60 + 30);
  pl.stop_min = hhmm(cfg.value("stop", "16:15"), 16 * 60 + 15);
  int wd = weekday(d);
  std::set<std::string> hol;
  if(cfg.contains("holidays") && cfg["holidays"].is_array())
    for(const J &h : cfg["holidays"])
      if(h.is_string()) hol.insert(h.get<std::string>());
  pl.market_day = wd >= 1 && wd <= 5 && !hol.count(pl.date);
  pl.in_window = pl.now_min >= pl.start_min && pl.now_min < pl.stop_min;
  if(!cfg.value("enabled", true)) pl.why = "disabled in the config";
  else if(paused) pl.why = "paused";
  else if(!pl.market_day) pl.why = hol.count(pl.date) ? "market holiday" : "weekend";
  else if(!pl.in_window) pl.why = "outside the window";
  else {
    pl.should_run = true;
    pl.why = "market day, inside the window";
  }
  return pl;
}

std::string hm(int m) {
  char b[16];
  std::snprintf(b, sizeof(b), "%02d:%02d", m / 60, m % 60);
  return b;
}

std::string now_text() {
  std::time_t t = std::time(nullptr);
  std::tm tm{};
  localtime_r(&t, &tm);
  char b[32];
  std::strftime(b, sizeof(b), "%Y-%m-%d %H:%M:%S", &tm);
  return b;
}

pid_t read_pid(const std::string &f) {
  std::ifstream in(f);
  long v = 0;
  if(!(in >> v) || v <= 1) return 0;
  return kill(static_cast<pid_t>(v), 0) == 0 ? static_cast<pid_t>(v) : 0;
}

// The manager holds manager.lock while it runs: a held lock means it runs
bool manager_running(const Paths &p) {
  int fd = open(p.lockfile.c_str(), O_RDWR | O_CREAT, 0644);
  if(fd < 0) return false;
  bool held = flock(fd, LOCK_EX | LOCK_NB) != 0;
  if(!held) flock(fd, LOCK_UN);
  close(fd);
  return held;
}

class Manager {
public:
  explicit Manager(Paths p) : p_(std::move(p)) {}

  int run() {
    fs::create_directories(p_.var);
    fs::create_directories(p_.logs);
    lock_fd_ = open(p_.lockfile.c_str(), O_RDWR | O_CREAT, 0644);
    if(lock_fd_ < 0 || flock(lock_fd_, LOCK_EX | LOCK_NB) != 0) {
      std::cerr << "ooa_manager: already running\n";
      return 1;
    }
    {
      std::ofstream o(p_.pidfile);
      o << getpid() << "\n";
    }
    std::signal(SIGTERM, on_stop);
    std::signal(SIGINT, on_stop);
    std::signal(SIGHUP, SIG_IGN);
    log("manager started (pid " + std::to_string(getpid()) + ", repo " + p_.repo + ")");
    while(!g_stop) {
      tick();
      int secs = std::max(5, cfg_.value("check_seconds", 15));
      for(int i = 0; i < secs * 5 && !g_stop; i++) {
        reap();
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
      }
    }
    stop_host("manager stopping");
    write_status("stopped");
    log("manager stopped");
    fs::remove(p_.pidfile);
    return 0;
  }

private:
  void tick() {
    cfg_ = load_config(p_);
    bool paused = fs::exists(p_.pausefile);
    Plan pl = plan_now(cfg_, paused);
    if(pl.date != day_) {
      day_ = pl.date;
      restarts_ = 0;
      given_up_ = false;
    }
    reap();
    if(pl.should_run && !host_) {
      int max_r = cfg_.value("max_restarts_per_day", 6);
      std::time_t now = std::time(nullptr);
      if(given_up_) {
      } else if(restarts_ >= max_r) {
        given_up_ = true;
        log("host stopped " + std::to_string(restarts_) + " times today: not restarted again until tomorrow (see " + host_log() + ")");
      } else if(now - last_exit_ >= cfg_.value("restart_wait_seconds", 60)) {
        start_host();
      }
    } else if(!pl.should_run && host_) {
      stop_host(pl.why);
    }
    write_status(paused ? "paused" : "running", &pl);
  }

  std::string host_log() const { return p_.logs + "/ooa_cores_host_" + day_ + ".log"; }

  void start_host() {
    std::vector<std::string> args = {p_.repo + "/automate/ooa_cores.sh", "host"};
    if(cfg_.contains("host_args") && cfg_["host_args"].is_array())
      for(const J &a : cfg_["host_args"])
        if(a.is_string()) args.push_back(a.get<std::string>());
    pid_t pid = fork();
    if(pid < 0) {
      log("ERROR - fork failed: " + std::string(std::strerror(errno)));
      return;
    }
    if(pid == 0) {
      setpgid(0, 0);   // its own process group: the stop reaches the publisher too
      int fd = open(host_log().c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
      if(fd >= 0) {
        dup2(fd, 1);
        dup2(fd, 2);
        close(fd);
      }
      int nul = open("/dev/null", O_RDONLY);
      if(nul >= 0) dup2(nul, 0);
      close(lock_fd_);
      std::signal(SIGTERM, SIG_DFL);
      std::signal(SIGINT, SIG_DFL);
      std::signal(SIGHUP, SIG_DFL);
      std::vector<char *> av;
      for(auto &s : args) av.push_back(const_cast<char *>(s.c_str()));
      av.push_back(nullptr);
      execv(av[0], av.data());
      std::perror("execv");
      _exit(127);
    }
    host_ = pid;
    host_started_ = std::time(nullptr);
    log("host started (pid " + std::to_string(pid) + "), log " + host_log());
  }

  void stop_host(const std::string &why) {
    if(!host_) return;
    log("stopping host (pid " + std::to_string(host_) + "): " + why);
    stopped_by_us_ = true;
    kill(host_, SIGTERM);   // the wrapper stops the host, then the publisher (its last publish has the final snapshot)
    for(int i = 0; i < 300 && host_; i++) {   // up to 60 s: the cores write their final snapshots, one last publish
      reap();
      if(host_) std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    if(host_) {
      log("host did not stop in 60 s: killed");
      kill(-host_, SIGKILL);
      waitpid(host_, nullptr, 0);
      host_ = 0;
      stopped_by_us_ = false;
    }
  }

  void reap() {
    if(!host_) return;
    int st = 0;
    pid_t r = waitpid(host_, &st, WNOHANG);
    if(r != host_) return;
    std::string how = WIFEXITED(st) ? "exit " + std::to_string(WEXITSTATUS(st)) : "signal " + std::to_string(WTERMSIG(st));
    host_ = 0;
    last_exit_ = std::time(nullptr);
    if(!stopped_by_us_) {
      restarts_++;
      log("host stopped by itself (" + how + ") after " + std::to_string(last_exit_ - host_started_) + " s; restart " +
          std::to_string(restarts_) + " in " + std::to_string(cfg_.value("restart_wait_seconds", 60)) + " s if still inside the window");
    } else {
      log("host stopped (" + how + ")");
    }
    stopped_by_us_ = false;
  }

  void write_status(const std::string &state, const Plan *pl = nullptr) {
    J s = {{"time", now_text()}, {"state", state}, {"pid", getpid()}, {"host_pid", host_},
           {"host_running", host_ != 0}, {"restarts_today", restarts_}, {"gave_up_today", given_up_}};
    if(host_) s["host_started"] = static_cast<std::int64_t>(host_started_);
    if(pl)
      s["plan"] = {{"date", pl->date}, {"window", hm(pl->start_min) + "-" + hm(pl->stop_min)}, {"market_day", pl->market_day},
                   {"should_run", pl->should_run}, {"why", pl->why}};
    std::string tmp = p_.statusfile + ".tmp";
    {
      std::ofstream o(tmp);
      o << s.dump(2) << "\n";
    }
    std::rename(tmp.c_str(), p_.statusfile.c_str());
  }

  void log(const std::string &m) {
    std::ofstream o(p_.logs + "/ooa_manager.log", std::ios::app);
    o << now_text() << " " << m << "\n";
  }

  Paths p_;
  J cfg_ = default_config();
  int lock_fd_ = -1;
  pid_t host_ = 0;
  std::time_t host_started_ = 0, last_exit_ = 0;
  bool stopped_by_us_ = false, given_up_ = false;
  int restarts_ = 0;
  std::string day_;
};

int start_background(const Paths &p, const char *self, bool quiet) {
  if(manager_running(p)) {
    if(!quiet) std::cout << "ooa_manager: already running (pid " << read_pid(p.pidfile) << ")\n";
    return 0;
  }
  fs::create_directories(p.logs);
  pid_t pid = fork();
  if(pid < 0) return 1;
  if(pid == 0) {
    setsid();
    int fd = open((p.logs + "/ooa_manager.out").c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
    if(fd >= 0) {
      dup2(fd, 1);
      dup2(fd, 2);
      close(fd);
    }
    int nul = open("/dev/null", O_RDONLY);
    if(nul >= 0) dup2(nul, 0);
    execl(self, self, "run", static_cast<char *>(nullptr));
    _exit(127);
  }
  for(int i = 0; i < 25 && !manager_running(p); i++) std::this_thread::sleep_for(std::chrono::milliseconds(200));
  bool ok = manager_running(p);
  if(!quiet || !ok) std::cout << (ok ? "ooa_manager: started" : "ooa_manager: did not start (see " + p.logs + "/ooa_manager.out)") << "\n";
  return ok ? 0 : 1;
}

int usage() {
  std::cerr << "usage: ooa_manager ensure|start|stop|status [--json]|pause|resume|plan|run\n";
  return 2;
}

}  // namespace

int main(int argc, char **argv) {
  if(argc < 2) return usage();
  std::string cmd = argv[1];
  Paths p = paths(argv[0]);
  fs::create_directories(p.var);
  std::string self = fs::canonical("/proc/self/exe").string();
  if(cmd == "run") return Manager(p).run();
  if(cmd == "ensure") return start_background(p, self.c_str(), true);
  if(cmd == "start") return start_background(p, self.c_str(), false);
  if(cmd == "stop") {
    pid_t pid = read_pid(p.pidfile);
    if(!pid || !manager_running(p)) {
      std::cout << "ooa_manager: not running\n";
      return 0;
    }
    kill(pid, SIGTERM);
    for(int i = 0; i < 350 && manager_running(p); i++) std::this_thread::sleep_for(std::chrono::milliseconds(200));
    std::cout << (manager_running(p) ? "ooa_manager: still stopping" : "ooa_manager: stopped") << "\n";
    return 0;
  }
  if(cmd == "pause" || cmd == "resume") {
    if(cmd == "pause") {
      std::ofstream o(p.pausefile);
      o << now_text() << "\n";
    } else {
      fs::remove(p.pausefile);
    }
    std::cout << "ooa_manager: " << cmd << "d; the manager acts at its next check\n";
    return 0;
  }
  if(cmd == "plan") {
    J cfg = load_config(p);
    Plan pl = plan_now(cfg, fs::exists(p.pausefile));
    std::cout << pl.date << " ET " << hm(pl.now_min) << ", window " << hm(pl.start_min) << "-" << hm(pl.stop_min)
              << (pl.market_day ? ", market day" : ", no market") << ": host " << (pl.should_run ? "should run" : "should not run")
              << " (" << pl.why << ")\n";
    return 0;
  }
  if(cmd == "status") {
    std::ifstream in(p.statusfile);
    J s = in ? J::parse(in, nullptr, false) : J();
    bool running = manager_running(p);
    if(argc > 2 && std::string(argv[2]) == "--json") {
      if(!s.is_object()) s = J::object();
      s["manager_running"] = running;
      std::cout << s.dump(2) << "\n";
      return 0;
    }
    std::cout << "manager: " << (running ? "running, pid " + std::to_string(read_pid(p.pidfile)) : std::string("not running")) << "\n";
    if(s.is_object()) {
      std::cout << "host: " << (running && s.value("host_running", false) ? "running, pid " + std::to_string(s.value("host_pid", 0)) : std::string("not running"))
                << ", restarts today " << s.value("restarts_today", 0) << (s.value("gave_up_today", false) ? " (gave up for today)" : "") << "\n";
      if(s.contains("plan"))
        std::cout << "plan: " << s["plan"].value("date", "") << " window " << s["plan"].value("window", "") << ": "
                  << s["plan"].value("why", "") << "\n";
      std::cout << "as of " << s.value("time", "") << (fs::exists(p.pausefile) ? " (PAUSED)" : "") << "\n";
    }
    return 0;
  }
  return usage();
}
