# Testing

## How to run

- `build\Release\GEOX.exe --selftest <dir>`: headless. It writes `<dir>\selftest.log` with PASS/FAIL lines, and the exit code is 0 when everything passes.
- `GEOX.exe --topology-test <dir> <log>` (0.19.0): topology rules, QC fixes and the safety helpers on synthetic data with known answers. Exit code = number of failures.
- `GEOX.exe --dbtest <dir>`: two-user PostGIS test. It needs a saved "Cartova Enterprise" connection (Insert ▸ Create Enterprise).
- `GEOX.exe --screenshot out.png --add <dataset>`: visual check.

All checks build their own synthetic data with known answers; no outside data is needed.

## Test suites

| Command | What it checks |
|---|---|
| `GEOX.exe --selftest <dir>` | Editing engine, attribute table, domains and subtypes, Calculate Field, File Geodatabase backup / restore, catalog copy, group layers, Data Reviewer, copy / paste, symbology import, bookmarks, geoprocessing tools |
| `GEOX.exe --topology-test <dir> <log>` | Topology rules, QC fixes, Auto Backup and the safety helpers, on synthetic data with known answers |
| `GEOX.exe --plugin-test <dir> <log>` | Plugin manifests, install from ZIP, enable / uninstall, running add-in commands, loading the example C++ plugin |
| `GEOX.exe --tools-test <dir> <log>` | Join Field, Eliminate, Smooth, Raster Calculator, Zonal Statistics |
| `GEOX.exe --trace-test <log>` | Trace on large lines |
| `GEOX.exe --backup-test <dir> <log>` | Scheduled backups of a `.gdb` and a `.gpkg` in `<dir>` |

PostgreSQL checks: `set CARTOVA_TEST_PG=localhost:55432:cartova_test:bk_src` before `--selftest`.
- They use a **disposable cluster**, created with `initdb -U cartova_test -A trust` in a temporary folder and started
  with `pg_ctl -o "-p 55432"`. An installed server is never used.
- Without `CARTOVA_TEST_PG` those checks are skipped.

## Not covered by automated tests

- Mouse-driven interaction (drag-and-drop in Contents, snapping during a live drag). Checked manually only.
- Esri SDE editing on a live server.
- `--dbtest` against a live database.
- Backup / restore against a live server (only the disposable test cluster was used).
- The new panes (Create / Modify Features, Reviewer Results, Rule Manager) are checked by screenshot, not by mouse automation.
