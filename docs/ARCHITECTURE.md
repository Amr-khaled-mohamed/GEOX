# Architecture

This document describes GEOX (Cartova) 0.19.0. Decisions are recorded in `docs/decisions/ADR-000x`.

## Stack
- **Language:** C++20.
- **UI:** Qt 6.8 Widgets.
- **Data:** GDAL 3.12 (vector and raster I/O, OGR SQL, VectorTranslate), GEOS (through OGR) and PROJ.
- **Database:** libpq (PostgreSQL / PostGIS).
- **Build:** MSVC 2022, with vcpkg for dependencies (ADR-0002).
- **Licences:** no GPL dependencies. The bundled `pg_dump` and `pg_restore` are under the PostgreSQL licence (see `docs/licenses`).

## Layers of the code (`src/`)
| Folder | Responsibility | Key types |
|---|---|---|
| `core/` | commands, project file, coordinate systems | `CommandRegistry` (every ribbon / menu / shortcut action, a before-run hook that starts editing), `Project`, `Crs` |
| `data/` | reading data | `VectorLayer` (features in map CRS, symbology, selection, pending edits, grid index), `RasterLayer`, `AttributeSource` (attribute reads, domains), `Subtypes` (GDB_Items subtype info), `GdalEnv` (in-memory password injection) |
| `map/` | map document and drawing | `MapDocument` (layers, groups, signals), `MapCanvas` (render, tools, sketch input and constraints) |
| `edit/` | editing engine | `EditSession` (undo commands, Save per layer in one transaction, Esri SDE / PostGIS / working copy writers, copy/paste), `Snapping`, `Tracer`, `VertexEditor` (map topology), `Sketch`, `Validator` (types, domains, subtypes), `Expression` (Calculate Field) |
| `gdb/` | File Geodatabase management | `GdbManager` (create GDB, feature dataset, class, table, fields, domains, rename, delete, backup / restore with manifest, catalog copy) |
| `db/` | databases | `PgConnection`, `Credentials` (Windows Credential Manager), `Enterprise` (Cartova Enterprise setup, read-only guard, Esri detection), `EditListener` (LISTEN/NOTIFY), `PgBackup` (pg_dump / pg_restore with verification) |
| `review/` | Data Reviewer and topology | `Reviewer` (rules, run), `Topology.cpp` (topology and data-quality rules, grid index), `ReviewStore` (GPKG store, workflow, comparison, reports) |
| `symbology/` | Pro symbology import | `CimImport` (CIM JSON from .lyrx / .aprx) |
| `gp/` | geoprocessing | `GpTools`, `Georeference` |
| `ui/` | window, panes, dialogs | `MainWindow`; panes: Contents, Catalog, Create Features, Modify Features, Attributes, Attribute Table, Reviewer Results, Identify, Symbology, Geoprocessing; dialogs: Database Connection, GDB (Fields, Domains, New Feature Class), Backup / Restore |

## Main flows
1. **Add data:**
   - Catalog, drag & drop or Add Data → `MainWindow::addPaths`.
   - Layers load in the background, reprojected to the map CRS.
   - Subtype symbology is applied by default.
2. **Edit:**
   - Any `edit.*` command, Create Features, the Attribute Table or Paste calls `ensureEditable`.
   - File sources are swapped for a GeoPackage working copy. Databases are edited in place.
   - Every change is a `QUndoCommand`. Attribute values are *pending* on the layer until Save.
   - `EditSession::save` writes each layer in one transaction, with a conflict check (PostGIS `cartova_rev`, SDE geometry checksum).
3. **Validate:**
   - `Validator::validateRow` runs before an attribute edit is accepted (Attributes pane, table, paste, calculate).
   - The Data Reviewer's Domain / Subtype Check uses the same function.
4. **Review:**
   - `review::run` reads the layers as displayed and evaluates the rules (in a worker thread).
   - `ReviewStore::addRun` stores the results (in a transaction) and carries accepted exceptions over.
   - The Reviewer pane inspects results and changes their status.
5. **Backup:**
   - `gdb::backupTo` / `pgbackup::backup` copy, verify against the source (items, record counts), and write a manifest.
   - Restores always target something new and are verified against the manifest.

## Safety rules built into the code
- **Read-only databases:**
  - The databases listed in the `db/readOnly` setting are checked in `enterprise::isReadOnlyDatabase` / `isReadOnlySource`.
  - Edits, imports, `enableEditing`, test restores and restore targets refuse it.
- **Passwords:**
  - They live only in Windows Credential Manager.
  - GDAL receives them from memory (`gdal::registerPassword` / `openName`), and `pg_dump` through the child process environment.
  - They are never written to project files, logs or command lines.
- **Original data:**
  - File sources are never written directly (working copies).
  - Destructive geodatabase operations (Delete, field changes) first make a backup that has been verified.
- **No overwrite:** backups, restores and catalog copies refuse an existing target.

## Threads
- **UI thread:** drawing, editing and stores.
- **Worker threads:**
  - Layer loading.
  - Map rendering (into a cache image).
  - Reviewer runs. They have cancel; results go back to the UI thread through queued calls.
  - Backup / restore jobs (`QThread::create`). The dialog stays responsive and streams the log.

## Tests
- **`app/selftest.cpp`** (`--selftest`):
  - Headless checks on synthetic data with known answers, and an optional disposable PostgreSQL cluster.
  - Results are in `docs/TESTING.md`.
- **Visual checks:** `--screenshot` with `--add`, `--table`, `--group`, `--dock` and `--tab`.
