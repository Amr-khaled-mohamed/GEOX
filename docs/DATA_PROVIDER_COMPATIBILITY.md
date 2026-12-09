# Data Provider Compatibility

The capabilities below were checked on the installed GDAL 3.12.4 (`ogrinfo --format OpenFileGDB`) and PostgreSQL 18 / PostGIS 3.7. The full matrix with reasons is in `docs/cr2/ASSESSMENT.md` §3. This file tracks what is **implemented and verified** in Cartova.

| Operation | File Geodatabase | GeoPackage (working copy) | Cartova PostGIS | Esri Enterprise GDB (SDE) |
|---|---|---|---|---|
| Browse, with feature datasets | **Verified** (selftest) | Tested | Implemented | Implemented (connection verified) |
| Create database | **Tested** (`createFileGdb`) | Tested | Implemented (Create Enterprise) | Unsupported (ArcGIS only) |
| Create feature dataset | **Tested**: created with its first class; spatial reference enforced | n/a | Schema (different concept) | Unsupported |
| Create feature class / table | **Tested** | Tested | via Import | Unsupported |
| Add / rename / alias / delete field | **Tested** | Partially (GDAL) | SQL (not in the UI yet) | Unsupported |
| Change field type with data | Refused on purpose (no silent conversion) | | | |
| Coded / range domains: create, assign, delete | **Tested** (round trip) | | | Read only |
| Subtypes | Read **Verified**; write Unsupported | | | Read Implemented; write Unsupported |
| Attribute rules | Kept untouched in files and backups; no read/write/execute | | | Unsupported |
| Rename / delete class | **Tested** (delete: a verified backup is made first) | | | Unsupported |
| Edit features | Through the working copy (source untouched) | **Verified** | Implemented | Implemented (not yet verified on server) |
| Verified backup | **Tested** by the selftest | | pg_dump: Not Started | pg_dump: Not Started |
