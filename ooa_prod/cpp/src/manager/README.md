# src/manager

`ooa_manager.cpp`: the OOA process manager (`cpp/bin/ooa_manager`, wrapper `automate/ooa_manager.sh`). It keeps the model
cores host running on market days inside its window, restarts it when it stops early, and stops it after the window
(1:15 PM on an early close). Cron only makes sure the manager runs.

## Docs

- [manager.md](../../../docs/manager.md)
