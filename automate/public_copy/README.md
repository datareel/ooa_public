# automate/public_copy

Files here replace the file at the same path in the public `ooa_prod/` copy when
`automate/ooa_prod_staging_sync.sh` refreshes it. OOA's own AI prompt policies are internal to ocacore (owner
12/09, as for OCA): the public copy carries these generic example prompts instead. They keep the context and output
format (`options_plan/1`), so the engine and the AI traders run the same, and leave the trading method to you. The
fixed rules core is internal too: its rules, test and description are replaced by stubs. Paths here are the copy's
paths after the name list is applied.

| File | Replaces |
|---|---|
| cpp/prompts/options_plan.md | ooa_prod's AI options trader prompt |
| cpp/src/agents/rules_model.cpp | the fixed rules core's rules (a stub that trades nothing; owner 12/09: "keep rules internal") |
| cpp/tests/test_rules_core.cpp | that core's test (the stub's test) |
| docs/personal_core.md | that core's description |
| docs/core_settings.md | the core settings of 12/14/2026, without ocacore's own values |
