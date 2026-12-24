# Building OOA

Rules: [AGENTS.md](../../AGENTS.md) section 1. Full reference: [../install.md](../install.md).

## 1. Check the tools (read only)

    g++ --version            # C++17; GCC 14 is what OOA is built and tested with
    cmake --version          # 3.16 or later
    openssl version          # DataReel's TLS (Alpaca, model APIs)
    pkg-config --modversion zlib
    python3 --version        # only for the optional helper scripts

On RHEL / Fedora the packages are `gcc-c++ cmake make openssl-devel zlib-devel`; on Debian / Ubuntu
`g++ cmake make libssl-dev zlib1g-dev`. Installing packages changes the system: ask the person first.

DataReel 7.5.2 and nlohmann/json are vendored in `cpp/3plibs/`: nothing to download.

## 2. Build

From the repository root:

    cmake -S cpp -B cpp/build -DCMAKE_BUILD_TYPE=Release
    nice -n 10 cmake --build cpp/build -j4

The programs go to `cpp/bin`. When OOA is already running from `cpp/bin` on this machine, build somewhere else and
replace the programs only when the person says so:

    cmake -S cpp -B /tmp/ooa_build -DCMAKE_BUILD_TYPE=Release -DOOA_BIN_DIR=/tmp/ooa_bin
    nice -n 10 cmake --build /tmp/ooa_build -j4

A good build ends with no compiler warnings. `cpp/bin/ooa --help` prints the command list.

## 3. The windows (optional)

The C++ windows need a static wxWidgets 3.3 build. CMake looks for
`~/3plibs/wxWidgets-3.3.4_epdb_rhel<N>/bin/wx-config`; point it elsewhere with `-DOOA_WX_CONFIG=/path/to/wx-config`.
Without it CMake prints "OOA C++ windows skipped" and builds everything else. Building wxWidgets itself is a long
step that changes `~/3plibs`: ask first. Configure it static (`--disable-shared`) with GTK 3.

## 4. Test

    ctest --test-dir cpp/build --output-on-failure

Every suite is expected to pass. Without Alpaca keys in the environment the one live test prints `skipped`; without
the windows `test_gui_start` is skipped. A failure is a stop-and-report (troubleshooting.md), not something to
patch around.

## 5. Menu entries (optional, per user)

    automate/ooa_desktop_files.sh             # dry run
    automate/ooa_desktop_files.sh --install   # ~/.local/share/applications/ooa_*.desktop and the icon

## 6. Done when

- `cpp/bin/ooa`, `cpp/bin/ooa_manager` (and the windows, when wanted) exist;
- `ctest` passed;
- `automate/ooa_engine.sh demo` answers on `http://127.0.0.1:8787/api/account` (`curl -s` it, then Ctrl-C the engine).
