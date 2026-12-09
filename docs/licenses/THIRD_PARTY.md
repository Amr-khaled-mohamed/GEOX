# Third-Party Components (Candidates — not yet adopted)

Nothing is adopted until the License Gate (PROMPT 2) checks it.

| Component | Purpose | License | Distribution note | Status |
|---|---|---|---|---|
| Qt 6.8.3 LTS (Widgets, Svg) | UI framework | LGPLv3 / Commercial | Dynamic linking (DLLs shipped by windeployqt); or buy Commercial | **Adopted (dev)** |
| Lucide icons 0.460.0 | UI icons (`resources/icons`) | ISC | Keep `LICENSE-lucide.txt`; credit in About | **Adopted** |
| Qt Advanced Docking System | Docking panes | LGPL 2.1 | Dynamic linking | Candidate |
| GDAL/OGR | Vector/raster I/O, OpenFileGDB | MIT | Check bundled driver deps (e.g. libtiff, curl) | Candidate |
| GEOS | Geometry ops | LGPL 2.1 | Dynamic linking | Candidate |
| PROJ | CRS | MIT | Ship proj.db | Candidate |
| libpq | PostgreSQL client | PostgreSQL License | — | Candidate |
| pg_dump, pg_restore (+ OpenSSL, zlib, lz4, zstd, gettext, libiconv, winpthreads DLLs) | Backup / Restore Database (`pg` folder) | PostgreSQL License; OpenSSL Apache-2.0; zlib; BSD-2 (lz4); BSD (zstd); LGPL-2.1 (gettext, libiconv, as separate DLLs); MIT (winpthreads) | — | Bundled |
| Boost.Geometry | R-tree | BSL-1.0 | — | Candidate |
| GoogleTest | Tests | BSD-3 | Not shipped | Candidate |
| Noto Naskh Arabic / Cairo | Arabic fonts | SIL OFL 1.1 | Bundle OK | Candidate |
| Esri FileGDB API | — | Proprietary | **Rejected** (distribution limits) | Rejected |
| QGIS Core | — | GPL v2+ | **Rejected** (conflicts with closed commercial + "from scratch") | Rejected |
