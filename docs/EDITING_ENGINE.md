# Editing Engine

Cartova 0.7.0 · CR2 Phases 1 and 3. Status values follow CR2 §13.

## Model

- Each edit is a `QUndoCommand` on one shared `QUndoStack`: create, delete, set geometries, set attributes. A multi-feature operation is one macro, so one undo step covers it.
- Edits live in memory until **Save**. Save writes each edited layer in **one transaction**, so either all of it is written or none.
- **Discard** undoes back to the last save.
- Writers, by data source:

| Source | How it is written |
|---|---|
| File Geodatabase | A GeoPackage working copy; Save also writes the changes into the original .gdb after a verified backup, then re-reads and verifies it (`src/gdb/WriteBack.cpp`, 0.8.0). |
| Shapefile, GeoPackage files | A GeoPackage working copy (ADR-0003). The source is not written. |
| Cartova Enterprise (PostGIS) | In place, through OGR inside a transaction. Conflict check uses `cartova_rev`. |
| Esri Enterprise GDB | In place, through SQL inside a transaction. `sde.next_rowid` / `next_globalid`; versioned classes go through `_evw` (DEFAULT); conflict check uses a geometry checksum. |

## Capabilities

| Capability | Status | Notes |
|---|---|---|
| Vertex move / insert (Ctrl+click) / delete (Delete, right-click) | Tested | `VertexEditor` |
| **Edge move** (drag a segment) | Verified | selftest |
| **Map topology** (shared vertices and edges move together) | Verified | two adjacent polygons: no gap, one undo step, one undo restores both. Toggle: Edit ▸ Map Topology (default on) |
| Snapping: Point, Endpoint, Vertex, **Edge**, Midpoint, Intersection | Verified | Vertex and Edge snaps tested |
| Snapping: **Perpendicular**, **Parallel** (from the last sketch vertex) | Perpendicular: Verified · Parallel: Implemented | |
| Per-layer snapping | Implemented | Contents ▸ List By Snapping |
| Tolerance in pixels or **map units**; **agent priority** (drag to reorder) | Implemented | Edit ▸ Snapping ▸ Snapping Settings… Saved in settings |
| Snap marker and snap tip (layer + agent) | Implemented | |
| Spatial index for snapping and selection (layers over 2000 features) | Verified | a layer of 3400 lines: every feature found |
| Trace | Implemented | |
| Reshape, Split, Merge, Extend/Trim, Clip, Planarize, etc. | Tested | selftest |
| **Attribute edits undoable**, written on Save in the same transaction | Verified | SUBTYPE_CD: pending → undo → redo → save → read back |
| Conflict detection | Implemented | PostGIS `cartova_rev`, SDE geometry checksum. `--dbtest` not yet run on a live server |
| **Edit History** pane (View ▸ History) | Implemented | The undo stack; clicking a step undoes or redoes to it |
| **Sketch right-click menu** and constraints | Implemented | Direction (A), Distance (D), Direction/Distance (G), Deflection (F), Absolute X,Y (F6), Delta X,Y (Ctrl+Shift+D), Parallel (P) and Perpendicular (E) to the edge under the pointer, Square and Finish (F3), Delete Sketch (Ctrl+Delete). A dashed guide shows the active constraint. |
| **Copy / Paste features** (Ctrl+C / Ctrl+V on the map, Ctrl+Shift+V = Paste Special) | Verified | 1 copied, 1 added, subtype carried, one undo step |
| **Attributes pane: layer row edits all selected features** | Tested | 2 features set in one request, per-feature validation |
| **Attribute table editing** | Verified | Cell edits with drop-downs, validation, pending values shown in bold, multi-row edits in one undo step, paste, Find & Replace, Calculate Field |
| **Validation** (type, length, NULL, coded and range domains, **subtype-specific domains**) | Verified | An invalid code is rejected, and only the subtype's codes are offered |
| Subtype default values on new features | Verified | Templates carry the subtype's default values |
| Segment types: Line, **Arc** (through point + end), **Right Angle** | Tested | The construction toolbar; arc geometry is self-tested (both directions, 270°, collinear) |
| Finish Part (multipart sketch, F4) | Tested | Two rings become one feature with 2 parts, in one undo step |

## Limits

- Map topology links **coincident vertices** only. A neighbour's vertex lying in the *middle* of an edited segment (a T-junction) is not moved. Pro behaves the same unless the neighbour has a vertex there.
- Curves (`MULTISURFACE`) from a File Geodatabase are written to the GeoPackage working copy as-is; GDAL warns that this is non-standard. When edited, curves are densified to straight segments.
