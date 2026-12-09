# Symbology

## ArcGIS Pro styles (0.16.0)

GEOX can use ArcGIS Pro's own symbols. They are drawn the same way Pro draws them.

### Where the symbols come from
- **ArcGIS Pro installed on the same computer:** GEOX reads `Resources\Styles\Styles.stylx` of that installation. That is about 2,050 point, 176 line and 200 polygon symbols: shapes, POI icons, arrows, roads, railways, boundaries, dashes, hatches and land-use fills.
- **Any `.stylx` you add**, such as company or project styles: Format Symbol ▸ ArcGIS Pro Styles ▸ Add Style (.stylx)... The list is remembered.
- **Fonts:** Pro's own fonts (the ESRI marker fonts in `Resources\Fonts`) are loaded from the installation when GEOX starts, so character markers look right.

Nothing from Esri is copied into GEOX or its installer. Esri's styles and fonts are licensed with ArcGIS Pro, so on a computer without Pro this tab only offers the styles you add.

### Using them
1. Open Symbology, then click the symbol, or double-click a class in Contents.
2. In the **ArcGIS Pro Styles** tab, choose the style and category, or search by name.
3. Click a symbol to preview it; double-click or Apply to use it.

Each class of a Unique Values or Graduated renderer can have its own Pro symbol. Contents and Symbology show the Pro symbol's picture.

Changing a colour or size in the Properties tab turns a Pro symbol into a simple GEOX symbol with those settings. The tab says so.

**Import Symbology (.lyrx / .aprx)** now keeps the full Pro symbols of the layer file, not only their colours.

### What the CIM renderer draws
| Part | Supported |
|---|---|
| Symbol types | CIMPointSymbol, CIMLineSymbol, CIMPolygonSymbol (text symbols are previewed) |
| Strokes / fills | CIMSolidStroke (width, caps, joins), CIMSolidFill, CIMHatchFill, CIMPictureFill, CIMGradientFill (as its first colour) |
| Markers | CIMVectorMarker (rings, paths, Bézier and arc curves, nested symbols, frame and anchor), CIMCharacterMarker (font glyph with its own fill and outline), CIMPictureMarker |
| Effects | Dashes, Offset |
| Marker placement | along the line at intervals, at the ends, on the line (start / middle / end), at ratio positions, on vertices, inside polygons (grid, random), polygon centre, on the outline |
| Colours | RGB, CMYK, HSV, HSL, Gray, Lab (with transparency) |

Not drawn yet: tapered and arrow geometric effects, 3D symbol layers, animated symbols, and symbol property connections (attribute-driven size, colour and rotation).

## Saved with the project

Each layer's symbology is saved in the project file:
- the symbol, including a Pro symbol;
- the renderer (single symbol, unique values or graduated colours) and its field;
- every class with its colour, outline, visibility and Pro symbol;
- subtype names and labels;
- the layer's opacity.

Reopening a project restores them. Before 0.16.0 symbology was reset when a project was reopened.
