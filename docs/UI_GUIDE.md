# GEOX UI guide

The source of truth is the brand kit at `E:\0.BUSLA\GEOX`. It contains the brand guide, logos, colours and fonts. This guide explains how the desktop app applies it, so that new screens stay consistent. The interface is English only.

## Name and files

- **Product name.** The product is **GEOX**. That name is used for the window title, the logo, `GEOX.exe`, `GEOXSetup-x.y.z.exe`, the Start menu, project files (`.geox`), and Documents\GEOX.
- **Compatibility with Cartova.**
  - Old `.cartova` projects still open.
  - Settings saved under the old name are copied once, on first start.
  - Saved passwords (`Cartova/…` in Windows Credential Manager) move to `GEOX/…` the first time they are read.
  - The installer keeps the same AppId, so it upgrades an existing installation in place.
- **Database objects.** Names inside existing GEOX Enterprise databases keep their `cartova` prefix (for example the `cartova` schema and the `cartova_admin` / `cartova_editor` / `cartova_viewer` roles). Renaming them would break databases that already exist.

## Tokens (`src/ui/Theme.{h,cpp}`)

| Token | Light | Dark | Use |
|---|---|---|---|
| chromeBg / ribbonBg | `#FFFFFF` | `#0A1424` / `#0E1A2C` deep navy | Header and ribbon. Light is **all white**: the user asked for no coloured band in the light theme. |
| paneBg (surface) | `#FFFFFF` | `#0E1A2C` | Panes and dialogs. |
| paneHeader (surface-2) | `#EEF2F6` ice | `#15253B` | Inputs, headers, secondary surfaces. |
| bg | `#F6F8FB` | `#070F1C` | Behind the panes. |
| border | `#E3E8EF` | `#22344C` | Hairlines. |
| text / textMuted | `#0D1B2A` ink / `#5B6B80` slate | `#FFFFFF` / `#A9B8C9` | Text. |
| icon / chromeText | `#042E50` navy | `#DCE6F0` / `#FFFFFF` | Icons and header text. |
| accent | `#2A7D0C` dark green | `#7BC40E` light green | Links, selected tabs, selection. |
| primary / onPrimary | `#2A7D0C` / white (5.2:1) | `#7BC40E` / navy (6.45:1) | Primary buttons. |
| focus | `#7BC40E` | `#7BC40E` | 2 px focus ring. |
| accentSoft | `#EAF5DC` | `#1B3322` | Hover and selected rows. |

**Contrast rule.** Never put white text on `#54A207`: the ratio is 3.2:1, which fails. Use dark green with white, or light green with navy.

## Type

- **Fonts.** Montserrat ships with the app, in `resources/fonts` (OFL). It is loaded at start-up, with Segoe UI as fallback.
- **Base size.** Text is 9 pt. Labels and buttons are 600 or 700. Pane titles are 700 in navy.
- **Headings.** Big titles such as the start page's "New" use Montserrat Black Italic, which echoes the italic X.

## Components

| Component | Style |
|---|---|
| Buttons | Radius 6. Secondary: outline. Primary: the default button, or `objectName "Primary"`. Use one primary action per screen. |
| Inputs | Radius 6. 2 px light-green focus ring. Command Search is a rounded pill. |
| Tabs | Muted text. The selected tab gets a green underline (3 px on the ribbon, 2 px elsewhere). |
| Menus and popups | Radius 8. Hover uses accentSoft. |
| Tooltips | Navy with white text, radius 6. |
| Progress | Green chunk on an ice track. |
| Empty states | `ui/EmptyState`: illustration, title, one sentence that says what to do next, and up to two buttons. Used on the empty map ("The map is ready.") and for "No recent projects yet." |
| Toasts | `ui/Motion.h`: navy pill with an accent bar and icon, at the bottom left of the map, about 3 s. Used for "Edits saved", "Project saved", and tool completed or failed. |

## Native controls

Controls use `resources/ui/*-light.svg` and `*-dark.svg`, chosen through `%m` in the stylesheet:
- check boxes and radio buttons: green when checked, with a hover outline;
- chevrons for drop-downs and number boxes;
- close and float buttons on pane title bars.

## Motion (`src/ui/Motion.{h,cpp}`)

- **Timing.** Animations last 150–250 ms with an OutCubic ease. Entrances move forward and slightly diagonally, echoing the X.
- **Where.**
  - Ribbon tab pages and start-page pages fade.
  - Panes fade in when opened.
  - The start page fades in and its hero slides in.
  - Toasts slide in.
  - The splash screen has a light-green sweep and fades out.
- **Reduce Motion.** View ▸ Reduce Motion turns animations off. The default follows Windows "Show animations". Screenshots and tests run without motion.

## Map

- **Selection.** Fill is light green `rgba(123,196,14,.25)`, outline is dark green `#2A7D0C`, 2.4 px.
- **Sketch.** Lines are mid navy `#0B4373`. The first vertex is dark green and the last is red.
- **Measure.** Lines are green `#54A207`.
- **Empty-map basemap.** "Add Basemap" picks Carto Light, or Carto Dark in the dark theme.

## Illustrations and icons

- **Illustrations** live in `resources/illustrations/illus-*.svg`. They are original GEOX-style vectors: stacked map layers, contour lines, the swoosh, pins, flat colours from the palette, and no text.
- **Dark variants** are produced when loaded: navy lines become `#DCE6F0`, ice becomes mid navy (`EmptyState::illustration`).
- **Icons** live in `resources/icons/geox-*.svg`. They use a 24 grid, 2 px round strokes and `currentColor`. The set: draw polygon, measure distance, measure area, buffer, intersect, coordinates, route, basemap, legend, locate, north up, export, layers, pin, filter. The other icons are Lucide (ISC licence), restyled to the same stroke.
- **Logos** are the brand-kit files and are never redrawn. Qt SVG cannot draw nested `<svg>` elements, so the horizontal logo copies in `resources/brand` have their inner `<svg>` written as an equivalent `<g transform>`. The geometry is identical.

## Screenshots

- `GEOX.exe --screenshot out.png [--dark] [--add data] [--dock dock.x] [--table Layer]`
- `GEOX.exe --start-page-shot out.png [--dark]`
- `GEOX.exe --splash-shot out.png`
