# GEOX

A desktop GIS for Windows for digitizing, editing and quality control (QC) of vector data, with a workflow
inspired by ArcGIS Pro. Written in C++20 with Qt 6.8 on GDAL, GEOS, PROJ and libpq. It does not need or use any
Esri software.

**Version:** 0.20.1 — see the [changelog](docs/CHANGELOG.md).

## What it does

- Opens File Geodatabases, GeoPackages, Shapefiles and PostgreSQL / PostGIS (including Esri enterprise geodatabases).
- Editing with undo, snapping, tracing, templates, domains and subtypes.
- QC tab: topology rules (polygon, line, point), Data Reviewer rules, data-quality checks and an Error Inspector with fixes.
- 87 geoprocessing tools.
- Data safety: read-only databases, verified backups before writing, scheduled and automatic backups.
- Plugins and add-ins: buttons that run your own Python / PowerShell / any program, or C++ plugins ([PLUGINS](docs/PLUGINS.md)).

## Build

Needs Visual Studio 2022 Build Tools (C++), CMake, Ninja, Qt 6.8.3 (msvc2022_64) and vcpkg.

```powershell
vcpkg install --triplet x64-windows-release --x-install-root=vcpkg_installed
.\build.ps1 -QtDir <Qt>\6.8.3\msvc2022_64 -VcpkgRoot <vcpkg>
```

Installer: `installer\make-installer.ps1` (Inno Setup 6). Tests: [TESTING](docs/TESTING.md).

## Docs

- [Architecture](docs/ARCHITECTURE.md), [Editing engine](docs/EDITING_ENGINE.md), [Data Reviewer and topology](docs/DATA_REVIEWER.md)
- [Geoprocessing tools](docs/GEOX_TOOLS.md), [Backup and restore](docs/BACKUP_AND_RESTORE.md), [Known limitations](docs/KNOWN_LIMITATIONS.md)
- [Plugins](docs/PLUGINS.md), [UI guide](docs/UI_GUIDE.md), [Third-party components](docs/licenses/THIRD_PARTY.md)

## License

MIT — see [LICENSE](LICENSE). Third-party components keep their own licenses — see
[Third-party components](docs/licenses/THIRD_PARTY.md).
