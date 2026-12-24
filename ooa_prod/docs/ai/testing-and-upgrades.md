# Tests, parity and upgrades

Rules: [AGENTS.md](../../AGENTS.md) section 1. References: [../install.md](../install.md#test),
[../DEVELOPMENT_MODEL.md](../DEVELOPMENT_MODEL.md).

## 1. The tests

    ctest --test-dir cpp/build --output-on-failure            # every suite passes
    cpp/build/tests/test_agents                               # one suite, every test's name and result

A suite prints `ok` or `FAIL` per test with the file and line of each failed check. The suites cover OCC symbols,
the event queue, pricing, the store, the ledger, fills, margin, golden scenarios with hand-computed results, the CLI
end to end, the HTTP API, recovery, the AI traders with stub models, the cores host and the windows' start checks.

## 2. Parity with the Python development version

The public repository ooa_public holds a Python twin of every module (`python/ooa`) and its copy of this source
(`ooa_prod/`). Its parity gates build small C++ drivers against this source and compare the results with the
Python, byte for byte:

    cd ooa_public
    automate/tests/run_ooa_python_tests.sh
    automate/tests/run_ooa_parity_tests.sh --prod /path/to/a/built/ooa_prod   # needs cpp/build and cpp/bin there

Every gate must say `0 mismatched` / `0 differ`. A change to a behaviour in C++ is made in the Python twin too.

## 3. Upgrading DataReel

Only to a newer DataReel **release tag** (never a branch or a beta):

1. Read the release notes of every release between the vendored one (`cpp/3plibs/datareel/version.txt`) and the
   new one.
2. Replace `include/ src/ utils/ docs/ai/ CMakeLists.txt LICENSE README* RELEASE_NOTES_* version.txt AGENTS.md` in
   `cpp/3plibs/datareel/` from `git archive <tag>` of the DataReel repository, and update `VENDORED.txt` (tag,
   commit, date, the previous tag).
3. Build in a scratch folder, run every suite, and in ooa_public the parity gates.
4. Update the version in `docs/install.md`, `cpp/README.md` and the READMEs.

## 4. Updating a node that runs OOA

1. Build and test in a scratch folder (building.md section 2).
2. With the person's go: stop what runs from `cpp/bin` (`automate/ooa_manager.sh stop`, close the windows) or wait
   for the market close, copy the new programs into `cpp/bin`, and start again (`automate/ooa_manager.sh start`).
3. On a second node, copy the same binaries (one build host) and compare `sha256sum` on both.
4. Check: `automate/ooa_manager.sh status`, `tail $OOA_DATA/cores/host.log`, the cores resumed from their journals.
