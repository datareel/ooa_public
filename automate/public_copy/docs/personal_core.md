# The fixed rules core

OOA's fixed-rules core runs with model backend `rules`: it reads the same context file an AI core reads and writes
the same `options_plan/1` plan, with no AI and no cost. OCA Core's own rules and settings are internal and are not
part of this source distribution (see "Scope of this license" in the NOTICE file).

In this copy `cpp/src/agents/rules_model.cpp` is a stub: every style answers a plan with no entries and says why
(test: `rules_stub_plan` in `cpp/tests/test_rules_core.cpp`). To run rules of your own, write them there; the
engine's risk gate, virtual fills, take profit / stop management, journal and scoreboard are the same as for the
AI cores (docs/cores.md). The rules, data and trading methods you write stay yours.
