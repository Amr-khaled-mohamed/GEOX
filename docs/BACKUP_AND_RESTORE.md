# Backup and Restore

This document covers CR2 §4 as of Cartova 0.6.0.

## Rules for every job
- A backup is only reported as successful after it has been **verified**.
- A restore **never overwrites anything**. It always creates a new File Geodatabase folder or a new database, and refuses to start if the target already exists.
- Read-only databases (the `db/readOnly` setting):
  - Backups of them are allowed, because `pg_dump` only reads.
  - A test restore is never run on their server.
  - They can never be a restore target.
- Passwords come from Windows Credential Manager. They are given to `pg_dump`/`pg_restore` through the child process environment (`PGPASSWORD`) and are never written to a file, the command line, or the log.
- Each job writes a log. The dialog shows it live, and it is also saved next to the backup.

## File Geodatabase
**Where:** Catalog → right-click a `.gdb`:
- **Backup Geodatabase...**
- **Restore From Backup...**
- **Backup Now**: a quick verified copy next to the original. It is also made automatically before Delete and before field changes.

On a folder: **Restore Geodatabase...**

**Backup** (`gdb::backupTo`):
1. Refuses to run while another program holds a write lock (`*.ed.lock` / `*.wr.lock`).
2. Copies every file of the `.gdb` folder.
3. Opens the copy and compares every feature dataset, feature class and table, with its record count, against the original.
4. Writes `<backup>.gdb.manifest.json`. It lists the source, time, user, Cartova version, `verified` flag, and the items with their counts.
5. Writes `<backup>.gdb.log`.

Because the whole geodatabase is copied, everything stored in it is preserved: domains, subtypes, attribute rules, relationship classes, topology, and editor-tracking settings.

**Restore** (`gdb::restoreTo`):
1. **Preview** shows the manifest and the item list before anything is written.
2. Copies the backup to a new folder and name.
3. Verifies the result against the manifest, or against the backup itself if there is no manifest.
4. Writes `<target>.gdb.restore.log`.

## PostgreSQL / PostGIS / Esri enterprise geodatabase
**Where:** Catalog → Connections → right-click a database connection:
- **Backup Database...**
- **Restore Database...**

**Tools:** `pg_dump`/`pg_restore` 18.x ship with Cartova in `<install>\pg`.
- They can back up servers from PostgreSQL 9.2 to 18.
- If they are missing, Cartova uses the newest installed PostgreSQL, then `PATH`.

**Backup** (`pgbackup::backup`):
1. Counts the rows of every user table (exact `count(*)`).
2. Runs `pg_dump --format=custom` on the whole database.
3. Writes `<file>.manifest.json` with the database, server version, geodatabase kind (`esri` / `cartova` / none), and the tables with their row counts.
4. **Verification 1:** `pg_restore --list` must read the dump back, and the number of TABLE DATA entries is reported.
5. **Verification 2 (Test restore, on by default):**
   - Restores into a temporary database `<db>_verify_<timestamp>` using `--no-owner --no-privileges`.
   - Compares every table's row count with the manifest.
   - Drops the temporary database. It is the only database Cartova ever drops.
   - Requires the `CREATEDB` privilege.

For an **Esri enterprise geodatabase**, the dump contains the `sde` schema. That includes `sde.gdb_items`, which holds domains, subtypes, attribute rules and relationship classes, along with versioning tables (`a`/`d` delta tables, `sde_states`). This is the PostgreSQL-native backup method that Esri documents for PostgreSQL geodatabases. Cartova does not change any of it.

**Restore** (`pgbackup::restore`):
1. **Preview** summarises the dump: object kinds and counts, the source database and the manifest totals.
2. Creates a new database with the name you give. It refuses names that already exist and the protected database.
3. Runs `pg_restore`. **Keep ownership** (option off) is required for Esri geodatabases. The `sde` login role and the data-owner roles must already exist on the target server, and the PostGIS version must be compatible.
4. Compares row counts with the manifest. If the restore is not fully verified, the new database is kept for inspection and the log lists every table that is missing or different.

## Tests (selftest)
These run when `CARTOVA_TEST_PG=host:port:user:database` points at a disposable test server. The development run used a private cluster created with `initdb` on port 55432.
- FGDB:
  - Backup is verified, and the manifest and log are written.
  - Backup refuses an existing target.
  - Preview works.
  - Restore to a new location keeps the domains.
  - Restore refuses an existing target.
- PostgreSQL:
  - Backup and test restore are verified.
  - The manifest has the right row count (250 roads).
  - Dump preview works.
  - Restore into a new database is verified.
  - Restore refuses an existing database and the protected name.

## Not covered (see KNOWN_LIMITATIONS.md)
- Scheduled or automatic backups.
- Point-in-time recovery (WAL archiving), which is a server administration task.
- Restoring an Esri geodatabase onto a server without the `sde` role. Esri requires this setup, and Cartova reports the `pg_restore` errors.
- Not yet run against the company Esri server. Run it there with Test restore on, and keep the first dump until it is checked in ArcGIS Pro.
