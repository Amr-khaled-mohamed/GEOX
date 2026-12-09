# Cartova — UI Inventory & Layout Specification (v0.1)

**المصادر:**
1. Screenshot مرجعي من المالك: ArcGIS Pro، مشروع `MyProject18`، تبويب **View** نشط، Dark theme، دقة 1920×1080.
2. بحث في توثيق ArcGIS Pro الرسمي (User interface، Pane sets، Contents pane، Snapping، Keyboard shortcuts).

**قواعد:** نأخذ **منطق التوزيع وطريقة الوصول للأوامر** فقط. لا شعارات ولا أيقونات Esri ولا ألوانها. التطوير الحالي **Light mode** (ADR-0001).
**ما لم يُتحقق منه:** صفحات توثيق Ribbon tabs وEdit tab أعادت 404؛ محتوى التبويبات غير الظاهرة في الصورة (Map/Edit/Insert/Analysis/Imagery/Share) مبني على الوثيقة + معرفة عامة ويُعلَّم *(غير مؤكد من المرجع)*.

---

## 1. خريطة المناطق (من الـ Screenshot — مقاسات نسبية على 1920×1080)

```
┌──────────────────────────────────────────────────────────────────────────────┐
│ QAT (≈ y 0–32)  │ Project name │ [ Command Search Alt+Q ] │ Account │ 🔔 ? _ □ ✕ │  Title bar
├──────────────────────────────────────────────────────────────────────────────┤
│ Project | Map | Insert | Analysis | View | Edit | Imagery | Share             │  Tab strip (≈ y 34–56)
├──────────────────────────────────────────────────────────────────────────────┤
│ [Group][Group][Group] ... Ribbon body (≈ y 56–150), Group labels at bottom   ⌃│  Ribbon (~95px)
├──────────────┬───────────────────────────────────────────┬───────────────────┤
│ Contents     │ [Map ✕] view tabs                         │ Catalog           │
│ (≈ 245px)    │                                           │ (≈ 480px)         │
│ Search  ▾    │                                           │ Project|Portal|Fav│
│ list-by icons│            MAP VIEW                       │ Search Project    │
│ Drawing Order│                                           │ ▸ Maps            │
│ ▾ Map        │                                           │ ▸ Toolboxes       │
│   ☑ Layer    │                                           │ ▸ Databases ...   │
│              ├───────────────────────────────────────────┤                   │
│              │ scale ▾ │ tools │   X,Y coords ▾ │ Sel: 0 ‖ ⟳│                   │  Map bottom bar (~24px)
└──────────────┴───────────────────────────────────────────┴───────────────────┘
```

| المنطقة | العرض/الارتفاع التقريبي | ملاحظات من المرجع |
|---|---|---|
| Title bar + QAT | ارتفاع ~32px | QAT يسار: New/Open/Save/Undo▾/Redo▾/Customize▾. وسط: اسم المشروع + Command Search. يمين: حالة الحساب، Notifications، Help، أزرار النافذة |
| Tab strip | ~22px | التبويب النشط بخط مميز وخط سفلي |
| Ribbon body | ~95px | أزرار كبيرة (32px icon + نص سطرين) وأزرار صغيرة (16px + نص) مكدسة 3 صفوف؛ اسم الـ Group أسفلها؛ فواصل رأسية بين Groups؛ زر طي الـ Ribbon يمين |
| Contents pane | ~245px يسار | عنوان + ▾ (Options) + 📌 Auto-hide + ✕؛ Filter + Search؛ صف أيقونات List-By؛ عنوان "Drawing Order"؛ شجرة Map ← Layers بـ Checkbox |
| View area | المتبقي | Tabs للـ Views (Map ✕)، ▾ لقائمة الـ Views يمين |
| Map bottom bar | ~24px داخل الـ View | Scale combobox، أدوات (Fixed zoom/Grid/Snapping/Constraints/...)، إحداثيات + وحدة ▾، Selected Features: N، Pause drawing، Refresh |
| Catalog pane | ~480px يمين | Tabs: Project / Portal / Favorites + ☰؛ Back + Home + Search Project؛ شجرة: Maps, Toolboxes, Databases, Styles, Folders, Locators |

## 2. Cartova — التعديلات على المرجع

| عنصر Pro | في Cartova | السبب |
|---|---|---|
| Portal tab في Catalog | **Servers/Connections** (PostGIS) | لا Portal؛ PostGIS هي بيئة التحرير |
| Styles, Locators | Styles لاحقًا؛ Locators خارج النطاق | Non-goals |
| Imagery tab | **Imagery** (Raster/Swipe/Transparency) | Digitizing من الصور جوهري |
| Share tab | **Data** + **QC** + **Project** tabs | الوثيقة القسم 2.2 |
| Sign-in | User/Role (PostGIS auth) | D3 |
| Scene / 3D groups في View | تُحذف | Non-goal (3D) |
| Help tab | يُضاف | Shortcuts, Guide, About, Diagnostics, Export Logs |

## 3. Ribbon — التبويبات والـ Groups (Cartova)

> كل أمر = `command_id` في Command Registry. الأمر غير المنفّذ يظهر **Disabled + Tooltip "Not implemented yet"**، أو لا يظهر.

### Project (Backstage — صفحة كاملة لا Ribbon)
New · Open · Recent · Save / Save As · Project Settings · Database Connections · Folder Connections · CRS Settings · Backups · Options (Language/RTL, Theme Light/Dark, Shortcuts, Display) · About

### Map
| Group | الأوامر |
|---|---|
| Clipboard | Cut · Copy · Paste |
| Navigate | Explore/Pan · Zoom In/Out · Full Extent · Previous/Next Extent · Fixed Zoom · Bookmarks▾ · Go To XY |
| Layer | Add Data▾ · Basemap▾ |
| Selection | Select▾ (Rectangle/Polygon/Lasso/Circle/Line) · Select By Attributes · Select By Location · Clear |
| Inquiry | Identify · Measure▾ (Distance/Area) |
| Labeling | Labeling toggle *(لاحقًا)* |

### Insert
New Map · Add Layer · Add Table · Bookmark · Graphics/Annotation *(لاحقًا)* · Layout *(لاحقًا)*

### Analysis
| Group | الأوامر |
|---|---|
| Geoprocessing | Tools (Geoprocessing pane) · History |
| Tools (gallery) | Buffer · Clip · Intersect · Union · Dissolve · Erase · Spatial Join · Near · Multipart→Singlepart |
| Validation | Geometry Validation · Topology Validation |

### View (مطابق للمرجع بعد الحذف)
| Group | الأوامر |
|---|---|
| Windows | Reset Panes▾ · Contents · Catalog Pane · Catalog View · Geoprocessing · Attribute Table · Editing · QC · History · Pane Sets▾ |
| Link | Link Views▾ *(لاحقًا)* |
| Accessibility | Theme (Light/Dark) · Language (AR/EN) · UI Scale |
| Navigation | Navigator *(لاحقًا)* |

### Edit *(غير مؤكد من المرجع — من الوثيقة 2.2)*
| Group | الأوامر |
|---|---|
| Clipboard | Cut · Copy · Paste · Duplicate |
| Manage Edits | **Save Edits** · **Discard Edits** · Edit Session status |
| Snapping | Snapping toggle▾ (modes + tolerance) · Trace |
| Features | **Create** (Create Features pane) · **Modify** (Modify Features pane) · Delete · Attributes |
| Selection | Select · Clear |
| Tools (gallery) | Move · Rotate · Scale · Reshape · Split · Merge · Extend · Trim · Continue · Reverse · Edit Vertices |
| Corrections | Geometry repair · Validate |

### Imagery
Add Raster · Transparency · Swipe · Flicker · Band Combination · Stretch · Build Overviews

### Data
Fields · Domains · Subtypes · Relationship Classes · Metadata · Data Source · Repair · Export/Package · Version History

### QC
Run QC · Rule Manager · Attribute/Geometry/Topology Checks · Manual Issue · Next/Previous Issue · Assign · Recheck · QC History · Reports

### Help
Shortcuts (F12) · User Guide · Diagnostics · Export Logs · About

### Contextual Tabs
Feature Layer (Appearance/Labeling/Data) · Raster Layer · Attribute Table · Active Edit Tool · Issue Actions

## 4. Contents Pane
- **List-By views (صف أيقونات):** Drawing Order · Data Source · Selection · Editing · Snapping · Labeling *(لاحقًا)*.
- Search + Filter (Visible / Not visible / Definition query / Tables / Broken source).
- لكل طبقة: Visibility ☑، وحالات: 🔒 Read-only، ✏️ Editable، ⚠️ Broken، 🔄 Loading، ● Unsaved.
- Context menu: Zoom To · Zoom To Selection · Attribute Table · Selectable · Editable · Snappable · Reference layer · Rename · Remove · Group · Properties · Export.

## 5. Catalog Pane
- Tabs: **Project · Connections · Favorites** + ☰ menu.
- Back · Home · Search.
- Project tree: Maps · Databases (PostGIS) · Folders · File Geodatabases · Rasters · Toolboxes *(لاحقًا)*.
- Details panel: CRS · Extent · Count · Fields. Drag → Map.

## 6. Map View Bottom Bar (من المرجع)
Scale combo (`1:6,707,838` ▾) · Fixed-scale · Grid · **Snapping toggle** · Constraints · Coordinates `39.5550100°E 30.9744926°N` + Format▾ (DD/DMS/Projected) · **Selected Features: N** · Pause Drawing ‖ · Refresh ⟳

## 7. Application Status Bar (Cartova — إضافة)
CRS · Edit session state (رمادي = لا جلسة، **برتقالي = تعديلات غير محفوظة**) · DB connection state · Background jobs/progress · Network state

## 8. Panes & Docking
- Dock / Undock / Float (شاشة ثانية) / Tab-stack / Auto-hide (📌) / Resize.
- **Pane Sets:** Mapping (Contents+Catalog) · Editing (Contents+Create Features+Modify Features+Attributes) · QC (Contents+QC Issues+Attribute Table).
- Save/Restore Layout لكل مستخدم + Reset Panes.

## 9. Keyboard Shortcuts (أولية — Shortcut Manager)
| Context | Shortcut | Action |
|---|---|---|
| Global | Ctrl+N / Ctrl+O | New / Open project |
| Global | Ctrl+S | Save Project (+ Prompt لو فيه Edits غير محفوظة — D7) |
| Global | Ctrl+Z / Ctrl+Y | Undo / Redo |
| Global | Alt+Q | Command Search |
| Global | F12 | Shortcuts dialog |
| Global | Ctrl+F1 | Collapse ribbon |
| Global | Ctrl+Tab / Alt+F7 | Switch views / panes |
| Map | Arrows | Pan |
| Map | = / - | Zoom in / out |
| Map | , / . | Previous / Next extent |
| Map | Hold C / Z / X + drag | Pan / Zoom in / Zoom out |
| Edit | Ctrl+Shift+C / M / T | Create / Modify / Attributes pane |
| Edit | F2 | Finish sketch |
| Edit | Esc | Cancel sketch |
| Edit | Space (hold) | Toggle snapping مؤقتًا |
| Edit | T | Show vertices |
| Sketch | A / D / G / F6 | Direction / Distance / Dir+Dist / Absolute XY |
| Sketch | P / E | Parallel / Perpendicular |
| Sketch | F8 | Streaming |

> اختصارات الحرف الواحد تعمل **فقط عندما يكون الـ focus على الخريطة**، لا داخل حقول الكتابة.

## 10. Snapping (Snapping pop-up)
Modes: Point · Endpoint · Vertex · Edge · Midpoint · Intersection · Perpendicular · Tangent *(لاحقًا)* · Grid.
Tolerance: 10px افتراضي (أو map units). Snap tip بجوار المؤشر (اسم الطبقة + نوع الـ Snap). Per-layer من Contents ← Snapping view.

## 11. Theme Tokens (Light افتراضي)
| Token | Light | Dark *(لاحقًا)* |
|---|---|---|
| `--chrome-bg` (Title/Ribbon) | `#F3F4F6` | `#2B2B2B` |
| `--pane-bg` | `#FFFFFF` | `#1F1F1F` |
| `--pane-header` | `#F7F8FA` | `#262626` |
| `--border` | `#D9DCE1` | `#3C3C3C` |
| `--text` | `#1F2328` | `#E6E6E6` |
| `--text-muted` | `#5B6370` | `#A0A0A0` |
| `--accent` (active tab/selection) | `#0F6CBD` | `#4BA3F5` |
| `--edit-dirty` | `#C2410C` | `#F97316` |
| `--error` / `--warning` | `#B42318` / `#B54708` | `#F97066` / `#FDB022` |
| Font | Segoe UI 9pt (EN) · Noto Naskh/Cairo (AR) | نفس |
