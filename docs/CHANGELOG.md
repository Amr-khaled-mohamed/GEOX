# Changelog

## 0.20.1

- License: **MIT** (`LICENSE`), shown in the installer.
- The installer has its own AppId, so it no longer upgrades installs of older private builds.
- Removed the one-time copy of settings from older private builds.

## 0.20.0

- **Plugins and add-ins** ([PLUGINS](PLUGINS.md)): a **Plugins** tab and **Plugin Manager** (install from ZIP,
  enable / disable, uninstall to `_removed`, Python program). Add-ins run Python, PowerShell, batch files or any
  program with the current layer, selection, extent and a parameter form, and can add their output to the map.
  C++ plugins (DLL, `src/plugins/PluginApi.h`) add buttons and panes. Plugins are installed disabled and GEOX asks
  before enabling one. Examples: `selection-to-csv` (Python) and `hello-cpp` (C++).
- Publisher and copyright: Amr Khaled. Settings are kept in `HKCU\Software\GEOX\GEOX`.
- `--plugin-test <folder> <log>`.

## 0.19.2 (first public source release)

GEOX is a desktop GIS for digitizing, editing and quality control of vector data, in C++20 / Qt 6.8 on GDAL, GEOS,
PROJ and libpq. This release contains:

- **Editing:** edit sessions with undo, snapping, tracing, map topology, templates, attribute table with domains and
  subtypes, working copies and verified backups before writing to a File Geodatabase.
- **QC tab:** 30 topology rules for polygons, lines and points (rule names as in ArcGIS Pro), Validate Topology and
  Validate Current Extent, Data Reviewer rules, data-quality checks (Unique Value, Sliver, Duplicate Vertices, Short
  Segment, Spike, Disconnected Lines), Error Inspector with fixes (Subtract, Merge, Merge To Largest, Create Feature,
  Extend, Trim, Snap, Repair, Explode, Split, Delete), statuses, exceptions, run comparison and reports.
- **Geoprocessing:** 87 tools on GDAL / GEOS; "Overwrite existing outputs" asks first and keeps a copy of what it replaces.
- **Data safety:** read-only databases (setting `db/readOnly`), passwords only in Windows Credential Manager, scheduled
  backups, Auto Backup of the File Geodatabases on the map, PostgreSQL backup / restore with pg_dump.
- **Symbology:** import from `.lyrx` / `.aprx`.
- **Tests:** `--selftest`, `--topology-test`, `--tools-test`, `--trace-test`, `--backup-test`.
