# Bookmarks

A bookmark is a saved map view: an extent in its own coordinate system, the map scale and the rotation. Bookmarks belong to a map of a project and are saved in the project file (`.geox`). They can be exported to a `.geobookmarks` file that other GEOX users import into their own projects.

## Where to find them

| Action | Where |
|---|---|
| New bookmark of the current view | **Map ▸ Bookmarks ▸ New Bookmark**, **Insert ▸ Bookmark**, `Ctrl+B`, or **New** in the Bookmarks pane |
| Go to a bookmark | **Map ▸ Bookmarks** (list), or click it in the Bookmarks pane |
| Manage | **Map ▸ Bookmarks ▸ Manage Bookmarks** opens the **Bookmarks** pane |
| Rename / Update to Current View / Delete / Properties / Export Selected | right-click a bookmark in the pane |
| Import | **Import** in the pane, **Map ▸ Bookmarks ▸ Import Bookmarks**, drag a `.geobookmarks` file onto GEOX, or open it with GEOX (file association) |
| Export | **Export** in the pane (choose the bookmarks), or right-click ▸ Export Selected |

The pane groups bookmarks by map, has a search box and a count, and shows imported bookmarks with their own icon. Delete asks for confirmation. Every change is saved in the project right away when the project has a file.

## Rules

- Names are required and must be unique **within a map**. The same name may exist in another map.
- Each bookmark has a stable id (UUID). Rename and Update keep it.
- Update to Current View keeps the name and replaces the extent, coordinate system and scale.
- Going to a bookmark:
  - The extent is transformed (PROJ) when the bookmark's coordinate system differs from the map's.
  - The saved scale is used when the coordinate systems match.
  - The transition is a short animation, or instant with View ▸ Reduce Motion.
- If an imported bookmark points to an area where none of your layers are, GEOX still goes there and says that the layers of the original project are not in this map.
- Bookmarks saved by older versions (Cartova) are read and get new ids.

## Import

The Import dialog shows the file name, the version that exported it, the bookmarks it holds and any problems in it. You choose:

- **Destination map.**
- **Which bookmarks** to import (check boxes, with the count).
- **What to do when a name already exists**, for each such bookmark:
  - *Import renamed* (`Name (2)`), the default;
  - *Keep existing*, so the file's bookmark is not imported;
  - *Replace existing*;
  - *Skip*.

Nothing is overwritten unless you choose *Replace existing*.

Imported bookmarks get new local ids and are marked `imported`. Their properties keep the original id, project, map, file name and the import date.

## Validation

A file is refused as a whole, with a reason, when:
- it is not JSON;
- its `format` is not `geox-bookmarks`;
- its `formatVersion` is newer than this GEOX can read;
- it has no usable bookmark.

A single record is skipped, and listed in the dialog, when:
- its name is empty;
- its extent is missing, not numeric, empty or reversed (`xmin ≥ xmax` or `ymin ≥ ymax`);
- its coordinate system is unknown to PROJ.

A record whose id repeats in the file is imported with a new id. A broken file never crashes GEOX.

## `.geobookmarks` format (version 1)

UTF-8 JSON, written atomically. It holds places only: no layers, no data, no file paths of the source project.

```json
{
  "format": "geox-bookmarks",
  "formatVersion": 1,
  "exportedAt": "2026-11-13T10:12:00Z",
  "application": "GEOX 0.14.0",
  "count": 1,
  "bookmarks": [
    {
      "id": "6f1d…",
      "name": "Main gate",
      "mapName": "Map",
      "projectName": "Stadium",
      "spatialReference": "EPSG:32633",
      "extent": { "xmin": 205000, "ymin": 385000, "xmax": 206000, "ymax": 386000 },
      "scale": 5000,
      "rotation": 0,
      "created": "2026-11-13T09:00:00Z",
      "modified": "2026-11-13T09:30:00Z",
      "source": "local"
    }
  ]
}
```

| Field | Required | Notes |
|---|---|---|
| `format`, `formatVersion` | yes | readers refuse other formats and newer versions |
| `bookmarks[].name` | yes | |
| `bookmarks[].spatialReference` | yes | `EPSG:xxxx` or WKT |
| `bookmarks[].extent` | yes | numbers, in `spatialReference` |
| `id`, `mapName`, `projectName`, `scale`, `rotation`, `created`, `modified`, `source`, `sourceInfo` | no | |

## Tests

`GEOX.exe --selftest <dir>` runs the 15 acceptance checks of the Bookmarks specification:
1. create and go back;
2. several bookmarks;
3. persistence after reopening;
4. rename;
5. update;
6. delete;
7. several maps;
8. export one;
9. export several;
10. import;
11. another user's project;
12. another coordinate system (EPSG:32633 → WGS 84);
13. duplicate names;
14. invalid files;
15. missing layers.

It also checks that bookmarks from older versions are read.

## Limitations

- A GEOX project has one map view ("Map"). Bookmarks can name other maps (and import into "Map 2" etc.), but only "Map" is drawn.
- GEOX maps are north-up, so the rotation is saved but is always 0.
- Bookmarks of 3D scenes, time, and bookmark thumbnails are not supported.
