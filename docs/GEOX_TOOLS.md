# GEOX geoprocessing tools

GEOX 0.10.0 ships its own geoprocessing tools. They are written in GEOX and run on the open-source libraries GDAL, GEOS and PROJ. No ArcGIS software is needed, and no Esri code is used: Esri's tools are compiled into ArcGIS Pro's DLLs, need its licence, and may not be copied.

Each tool is organised **like ArcGIS Pro**:
- the same toolbox and toolset;
- the standard tool name, for example `Buffer_analysis`;
- the same parameter names, for example `in_features` and `out_feature_class`;
- the same keywords, for example `ALL`, `NO_FID`, `JOIN_ONE_TO_ONE`.

The tool dialog is the same Pro-style dialog: categories, choices, field lists from the input, units, and Copy Python Command. Outputs go to the project geodatabase.

## Tools in 0.10.0 (87)

| Toolbox ▸ Toolset | Tools |
|---|---|
| Analysis ▸ Extract | Clip, Select, Table Select, Split |
| Analysis ▸ Overlay | Erase, Intersect (2+ inputs), Union (2+ inputs), Identity, Symmetrical Difference, Update, Spatial Join |
| Analysis ▸ Pairwise Overlay | Pairwise Dissolve |
| Analysis ▸ Proximity | Buffer (distance or field; full/left/right/outside; round/flat; dissolve none/all/list), Multiple Ring Buffer, Near, Generate Near Table |
| Analysis ▸ Statistics / Summarize | Summary Statistics (SUM, MEAN, MIN, MAX, RANGE, STD, VARIANCE, COUNT, FIRST, LAST, MEDIAN, MODE, UNIQUE, CONCATENATE), Frequency, Summarize Within |
| Data Management ▸ Fields | Add Field, Delete Field, Alter Field, Calculate Field |
| Data Management ▸ Features | Calculate Geometry Attributes, Add XY Coordinates, Copy Features, Delete Features, Feature To Point, Feature Vertices To Points, Points To Line, Polygon To Line, Feature To Polygon, Multipart To Singlepart, Repair Geometry, Check Geometry, Minimum Bounding Geometry, Generate Points Along Lines |
| Data Management ▸ General / Table | Merge, Append, Sort, Delete Identical, Find Identical, Copy Rows, Get Count |
| Data Management ▸ Generalization | Dissolve (with statistics, single/multipart) |
| Data Management ▸ Feature Class / Table / Workspace | Create Feature Class, Create Table, Create File Geodatabase, Create Fishnet, XY Table To Point |
| Data Management ▸ Projections | Project, Define Projection, Project Raster |
| Data Management ▸ Raster | Clip Raster, Resample, Copy Raster, Mosaic To New Raster, Get Raster Properties, Build Pyramids |
| Conversion | Export Features, Export Table, Feature Class To Feature Class, Table To Table, Table To Excel, Excel To Table, Features To JSON, JSON To Features, KML To Layer, Raster to Polygon, Raster to Point, Polygon to Raster, Feature to Raster |
| Spatial Analyst / 3D Analyst ▸ Surface | Slope, Aspect, Hillshade, Contour (lines or polygons) |
| Spatial Analyst ▸ Extraction / Reclass | Extract by Mask, Extract by Rectangle, Reclassify |
| Editing ▸ Generalization / Densify | Generalize, Densify |
| Cartography ▸ Generalization | Simplify Line, Simplify Polygon, Smooth Line, Smooth Polygon (PAEK, 0.18.0) |
| Data Management ▸ Joins / Generalization (0.18.0) | Join Field (in place, first match, duplicate names get _1), Eliminate (largest area or longest shared border; exclusion expression and exclusion layer) |
| Spatial Analyst ▸ Map Algebra (0.18.0) | Raster Calculator: rasters in double quotes, + - * / // % **, comparisons, & \| ~, Con, SetNull, IsNull, Abs, Sqrt, Square, Exp, Ln, Log10, Log2, trigonometry, Int, Float, RoundUp, RoundDown, Power, Mod, Min, Max. Several rasters: their intersection, on the largest cell size, as in Pro. Integer result when every operand is an integer |
| Spatial Analyst ▸ Zonal (0.18.0) | Zonal Statistics, Zonal Statistics as Table: polygon zones or an integer zone raster; MEAN, MAJORITY, MAXIMUM, MEDIAN, MINIMUM, MINORITY, RANGE, STD, SUM, VARIETY, ALL, MIN_MAX, MEAN_STD, MIN_MAX_MEAN; COUNT and AREA columns |

## How they behave (like ArcGIS)

- **Paths** use ArcGIS conventions: `C:\data\a.gdb\Roads`, `C:\data\roads.shp`, `C:\data\b.gpkg\main.Roads`. Output to a folder without an extension writes a shapefile, as in ArcGIS.
- **Overwrite** is off by default. An existing output gives `ERROR 000725`, a missing input gives `ERROR 000732`, and a missing required value gives `ERROR 000735`.
- **Overlay outputs** carry `FID_<input>` and the attributes of every input. Duplicate field names get `_1`, `_2`. The output geometry is the lowest dimension of the inputs.
- **Distances** such as "10 Meters" are converted to the data's units.
- **Tools that change their input** (Add Field, Calculate Field, Near, Append, Delete Features, Repair Geometry, Generalize, and others) ask first. They make a verified backup of the File Geodatabase before running.
- **Calculate Field** understands:
  - `!FIELD!` and GEOX's functions (`upper`, `round`, `concat`, ...);
  - Python spellings such as `!NAME!.upper()`;
  - Arcade `$feature.NAME`;
  - `!shape.area!` and `!shape.length!`.
- **Read-only databases:** the databases in the `db/readOnly` setting are refused.

## Environments (0.15.0)

Like ArcGIS Pro, environment settings are additional settings that every tool honours when it reads
its inputs and writes its outputs.
- **Analysis ▸ Environments** sets them for all tools; they are saved per user.
- **Environments...** in a tool's dialog sets them for that tool only.
- Settings that differ from the defaults are listed at the top of the tool messages.

| Environment | What GEOX does |
|---|---|
| Current Workspace | Default location of tool outputs (else the project geodatabase). |
| Scratch Workspace | Stored, for tools that need temporary data. |
| Output Coordinate System | Outputs are projected to it. Project, Batch Project and Define Projection use their own parameter instead, like Pro. |
| Processing Extent | Default, Current Display, or a typed extent in the map's coordinate system. Only input features that intersect it are processed. |
| XY Resolution / XY Tolerance | Written into new File Geodatabase feature classes (for example `0.0001 Meters`). |
| Output has Z / Output has M | Same As Input (the default; Z and M of the input are kept), Enabled or Disabled. |
| Transfer Geodatabase Field Properties | On by default. Domains (created in the output when missing), aliases and default values travel with the fields into a File Geodatabase or GeoPackage. |
| Transfer Field Domain Descriptions | Outputs that cannot hold domains (shapefile, CSV, Excel, GeoJSON) get a `d_<field>` column with the coded-value description. |
| Preserve Global IDs | Off (the default): the output gets new GlobalIDs. On: the input's GlobalIDs are kept. |
| Maintain Attachments | Not available yet: attachments are not copied. |

File Geodatabase outputs also get `Shape_Length` / `Shape_Area`, maintained by the geodatabase, as in ArcGIS.

Environments apply to the tools that read and write through GEOX's shared helpers, which is most
vector tools (Export Features, Copy Features, Clip, Buffer, Dissolve, Merge, ...). Raster
environments (Cell Size, Snap Raster, Mask) are not implemented yet.

## Limitations

| # | Limitation |
|---|---|
| T1 | Geodesic options (Buffer GEODESIC, Near GEODESIC) are computed planar in the data's coordinate system, with a warning. |
| T2 | XY tolerance (cluster tolerance) is accepted but not applied. Results use the exact geometry. |
| T3 | Field maps (`field_mapping`) are not applied. Fields are matched by name, and Spatial Join takes the first match. |
| T4 | Calculate Field has no Python code blocks or functions. Only expressions are evaluated. |
| T5 | Rasters are written as GeoTIFF. GDAL cannot write rasters inside a File Geodatabase. |
| T6 | Minimum Bounding Geometry CIRCLE and RECTANGLE_BY_WIDTH are computed as RECTANGLE_BY_AREA. Polygon To Line does not identify neighbours. |
| T7 | Large overlays run in memory. Each input is read once, and the spatial search is by envelope. |
| T8 | Eliminate: Pro eliminates the layer's selected polygons. GEOX tools receive datasets, not selections, so the polygons to eliminate are given by an expression (e.g. `Shape_Area < 10`). |
| T9 | Smooth Line / Smooth Polygon: only PAEK (no Bezier interpolation). Smoothed polygons that cross themselves are repaired. Topology between neighbouring polygons is not kept (Pro's error options are not available). |
| T10 | Zonal statistics: polygon zones are rasterized on the value raster's cells (cell centres). Overlapping zones: the smaller one wins. |

## Tests

`--tools-test <folder> <log>` (0.18.0) builds small datasets and checks Join Field, Eliminate, Smooth Line / Polygon, Raster Calculator (Con, mixed cell sizes, SetNull, bad expression) and Zonal Statistics (polygon and raster zones). 26 checks.

The `--selftest` suite checks the tools on synthetic data with known answers. Examples:
- On a synthetic DEM:
  - Slope of a plane is 8.05°.
  - Contour, Reclassify with Raster to Polygon (2 zones), and Extract by Rectangle (50 rows) are checked.
- Error codes 000725 and 000732 are reported, and read-only databases are refused.
