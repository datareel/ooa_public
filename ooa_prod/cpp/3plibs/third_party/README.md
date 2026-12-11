# third_party

Header-only third party libraries, copied from osa_prod's cpp/3plibs/third_party (same versions).

| Directory | What it is for |
|---|---|
| nlohmann/ | nlohmann/json 3.11.3 (json.hpp, MIT license, LICENSE.MIT): reading JSON (journals, config, API answers). ooa writes its journal with its own writer (core/json_writer.h) so the bytes match OSA's ledger style. |
