# Database Schema

This document describes Cartova 0.7.0. Cartova creates the following stores. It never creates objects inside an Esri geodatabase or inside a read-only database.

## 1. Cartova Enterprise (PostgreSQL + PostGIS), made by Insert ▸ Create Enterprise
| Object | Purpose |
|---|---|
| extension `postgis`; schemas `cartova` (system) and `data` (layers) | |
| `cartova.schema_migrations(version int PK, applied_at timestamptz)` | schema version |
| `cartova.audit(id bigserial PK, table_schema, table_name, gid, ...)` + index `audit_table_gid` | edit audit trail (deletes and changes) |
| function `cartova.track_edits()` | sets `cartova_rev` (1 on insert, +1 on update), editor tracking, and `pg_notify('cartova_edits', {schema, table, ...})` |
| layers in `data`: `gid serial PK`, `geom geometry(<type>, <srid>)`, the source fields | import uses `-lco FID=gid GEOMETRY_NAME=geom`, `PROMOTE_TO_MULTI` |
| per editable table: `cartova_rev integer`, `created_by`, `created_at`, `modified_by`, `modified_at` | `cartova_rev` drives **conflict detection** (a Save that finds another revision refuses to overwrite) |
| triggers `cartova_track` (BEFORE INSERT OR UPDATE) and `cartova_track_del` (AFTER DELETE) → `cartova.track_edits()` | editor tracking, audit, and multi-user refresh (LISTEN `cartova_edits`) |
| roles `cartova_viewer` ⊂ `cartova_editor` ⊂ `cartova_admin` (NOLOGIN) | viewer: SELECT; editor: INSERT/UPDATE/DELETE + sequences; admin: CREATE in `data`. Default privileges keep new tables covered. |

Editing is refused on a read-only database. The databases listed in the `db/readOnly` setting are read-only.

## 2. Esri Enterprise Geodatabase (read and data edits only)
Cartova uses, but never alters, the following:
- `sde.gdb_items`: feature datasets, classes, subtypes and domains, read from the definition XML.
- `sde.next_rowid(owner, table)` and `sde.next_globalid()` for new rows.
- Versioned classes are edited through `<table>_evw` after `sde.sde_set_current_version('sde.DEFAULT')`.
- Branch-versioned and archive-enabled classes are not edited.

## 3. Working copies (File sources)
- `<workspace>\<project>.gpkg` has one table per edited layer, copied with `-preserve_fid`.
- `originSource` and `originLayer` in the project point back to the original. That is how its subtypes and domains are found.

## 4. Data Reviewer store: `<project>.reviewer.gpkg`
All three are non-spatial GeoPackage tables. Each has the GeoPackage FID as its primary key.

**`rules`**
| column | type | |
|---|---|---|
| fid | integer PK | |
| definition | text (JSON) | `id, name, type, layerName, source, sourceLayer, otherName, otherSource, otherLayer, field, where, value, severity, enabled` |

**`runs`**
| column | type |
|---|---|
| fid | integer PK (run id) |
| started, finished | text (ISO 8601) |
| run_by | text |
| rule_count, result_count | integer |

**`results`**
| column | type | |
|---|---|---|
| fid | integer PK (result id) | |
| run_id | integer64 | → runs.fid |
| rule_id, rule_name, rule_type | text | |
| severity | integer | 1..5 |
| layer_name, source, source_layer | text | the reviewed data |
| feature_id | integer64 | −1 when not one feature (gap, overlap place) |
| description | text | |
| wkt | text | error location in the map CRS |
| rkey | text | stable key across runs (comparison, exception carry-over) |
| status | text | Open / Reviewed / Resolved / Exception / Verified |
| note, history | text | history: one line per change (time, user, from → to, note) |
| updated_by, updated | text | |

## 5. Backups
- **File Geodatabase:**
  - `<name>.gdb` is the copy.
  - `<name>.gdb.manifest.json` holds `kind, source, created, createdBy, cartovaVersion, verified` and `items[] {name, dataset, kind, geometry, count}`.
  - `<name>.gdb.log` is the backup log; `.restore.log` is written on restore.
- **PostgreSQL:**
  - `<file>.backup` is the `pg_dump` custom format.
  - `<file>.backup.manifest.json` holds `kind, database, host, port, serverVersion, geodatabase, created, createdBy, cartovaVersion, format` and `tables[] {schema, table, rows}`.

## 6. Settings (Windows registry, `HKCU\Software\GEOX\GEOX`)
- **Connections and folders:** `db/connections` (no passwords), `catalog/folders`, `catalog/favorites`.
- **Editing:** `snapping/*`, `edit/mapTopology`.
- **Panes:** `create/favorites`, `modify/mytools`.
- **Reviewer:** `reviewer/allowSelfVerify`.
- **Symbology import:** `symbology/lastDir`.
- **Read-only databases:** `db/readOnly`.

Passwords are stored only in Windows Credential Manager.
