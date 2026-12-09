# Known Limitations

Last updated 2026-12-07 (GEOX 0.19.0). Each item says why it is limited and whether a fix is planned.

## Data and editing

| # | Limitation | Reason | Plan |
|---|---|---|---|
| L1 | File Geodatabase **subtypes** and **attribute rules** are read, never created or edited. Per-subtype domains and defaults are read and used. | GDAL has no API to write them; they live in Esri's internal `GDB_Items` XML. | Unsupported without ArcGIS (owner decision, CR2). GEOX does not use ArcGIS software (owner decision, 0.11.1). |
| L2 | Attribute rules (Arcade) are **not executed**. | No Arcade engine outside Esri. | Cartova's validator (CR2 P3) and Data Reviewer rules (CR2 P6) cover the checks. |
| L3 | Esri Enterprise GDB: no schema changes (feature classes, fields, domains, feature datasets). | Objects must be registered by ArcGIS. | Schema changes stay in ArcGIS Pro; Cartova edits data only (owner decision). |
| L4 | Esri Enterprise GDB: **branch-versioned** and **archive-enabled** classes are not edited. | Branch versioning only accepts edits through a feature service, and archiving is maintained by ArcGIS. | Edits are refused with a message. |
| L6 | File Geodatabase edits are written into the original .gdb on Save (0.8.0), after a verified backup (once per geodatabase per session), and verified by re-reading. Shapefile and GeoPackage sources are still edited through a working copy only. Attribute rules are not executed while writing (L2). Coordinates are stored at the geodatabase's XY resolution. | Owner decision (0.8.0). | Shapefile write-back if needed. |
| L8 | Databases listed in the `db/readOnly` setting are read-only in GEOX. They are never an import, edit or restore target. | By design. | Permanent. |
| L9 | Live edit notifications (LISTEN/NOTIFY) only work on Cartova Enterprise databases. Esri SDE layers are polled every 20 s instead (0.18.7). | No triggers are added to Esri tables. | Done (polling). |
| L10 | SDE editing (next_rowid, versioned views) was verified on a production server (GEOX 0.17.2). | | Done. |
| L11 | Multipart features: F4 Finish Part in the sketch; Copy/Paste and Array keep multipart features whole. Mirror and Copy Parallel still work part by part. | | |
| L12 | Segment types: Line, **Arc (3-point)** and **Right Angle** are available. Tangent curve, Bézier, endpoint arc and true curves are not; arcs are stored as densified vertices (about 4° steps). | Data is written as straight segments (GeoPackage working copy / SQL). | Tangent curve planned. |
| L13 | Calculate Field supports `!FIELD!`, numbers, text, `+ - * /`, comparisons (`= != <> < <= > >=`), `and / or / not`, `null`, parentheses and 22 functions (iif, isnull, upper, lower, title, trim, len, left, right, mid, replace, concat, coalesce, str, number, round, abs, floor, ceil, int, now, today). There is no Python and no Arcade. | No script engine is bundled. | — |
| L14 | Field management from Cartova works on File Geodatabase classes only. | Esri SDE schema stays in ArcGIS (L3). Shapefile/GeoPackage schema editing is not built. | Planned for GeoPackage. |

## Backup and restore
| # | Limitation | Reason |
|---|---|---|
| B1 | Scheduled backups exist since 0.18.7 (Project ▸ Backups). They copy and verify; they do not back up attachments separately from their geodatabase. | — |
| B2 | Restoring an Esri geodatabase needs the `sde` role and the data-owner roles on the target server. | This is Esri's documented requirement. Cartova reports the `pg_restore` errors. |
| B3 | Database backup and restore have not yet been run against a production server. They were tested on a disposable PostgreSQL 18 / PostGIS cluster. | Needs a run there with Test restore on. |

## Data Reviewer
| # | Limitation | Reason |
|---|---|---|
| R1 | This is not Esri Data Reviewer. Esri reviewer rules (`.rbj`, attribute-rule based) are not imported. | Esri extension with its own licence and no public API (CR2 feasibility). |
| R2 | Results are stored per project in `<project>.reviewer.gpkg`, not shared on a server. | Owner decision (CR2). |
| R3 | Distances and areas in rules are in the layer's own units. | No unit conversion yet. |
| R4 | Topology rules (0.19.0) run within one layer or between two layers, like ArcGIS Pro's rules. There is no topology dataset: rules live in the project's reviewer store, and validation does not snap or move vertices (Pro's cluster processing). The XY tolerance of a rule only decides what counts as touching. | GEOX never changes data while validating. |
| R5 | Fixes offered: Subtract, Create Feature, Merge To Largest, Merge (pseudo nodes), Extend, Trim, Snap, Repair, Explode, Split (Planarize), Delete, Mark as Exception. Overlaps also get Merge (keep the overlap in one feature) and Merge into one feature. Extend / Trim / Snap reach every visible line / polygon layer. | — |
| R6 | Must Not Self-Intersect reports crossing points; a line end touching its own interior is allowed. Polygon "Boundary Must Be Covered By" and the line "Covered By" rules compare with a buffer of the XY tolerance, so a tolerance of 0 means "exactly on". | — |

## Symbology import (.lyrx / .aprx)
| # | Limitation |
|---|---|
| S1 | Only the Simple and Unique Values renderers are imported (solid fill and stroke colour, width, transparency, marker size). Class Breaks, dot density and heat maps are reported as unsupported. Hatched or gradient fills, picture markers and effects become their nearest solid colour. |
| S2 | `.aprx` files from ArcGIS Pro 3.x (JSON CIM) are read. Older binary projects are not. |
| S3 | The Format Symbol gallery offers solid symbols (ArcGIS 2D names, roads, utilities) plus the user's favorites. Hatch, dash patterns, picture and character markers are not drawn. |

## User interface
| # | Limitation |
|---|---|
| U1 | Data dropped on Contents is inserted at the drop position (above the layer under the drop line). Database layers and files dropped together keep their load order. |
| U2 | Group layers are one level deep (no nested groups). |

## Geoprocessing environments
| # | Limitation |
|---|---|
| E1 | Maintain Attachments is not implemented: attachments are not copied by tools. |
| E2 | Processing Extent offers Default, Current Display and a typed extent. Union / Intersection of Inputs are not offered. |
| E3 | Raster environments (Cell Size, Snap Raster, Mask, Compression) and Geographic Transformations are not implemented; PROJ chooses the transformation. |
| E4 | Subtypes and attribute rules are not transferred (they cannot be written without ArcGIS, see L1). |
