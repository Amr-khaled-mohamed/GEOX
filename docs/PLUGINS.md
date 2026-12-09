# Plugins and add-ins

GEOX can be extended without changing its code. A **plugin** is a folder with a `plugin.json` file. Its
commands become buttons in their own group on the **Plugins** tab.

- **Add-ins (no compiling):** each command runs a script or program: Python, PowerShell, a batch file or
  any `.exe`. GEOX passes it the current layer, the selection, the map extent and the values the user
  typed in a small form, shows what it prints, and can add the file it made to the map.
- **C++ plugins:** a DLL built against `src/plugins/PluginApi.h`, for buttons, panes and access to the map
  from inside GEOX.

## Installing

**Plugins ▸ Plugin Manager**

- **Install from ZIP:** the ZIP holds `plugin.json` at its top, or inside its only folder. A new plugin is
  installed **disabled**; tick **Enabled** to use it (GEOX asks first).
- **Uninstall:** the plugin's folder is moved to `plugins\_removed` (nothing is deleted). Its buttons go
  away when GEOX restarts.
- **Python...:** the Python program used by `"run": "python"` commands (default: `python` on the PATH). A
  Python that has GDAL, for example the one that comes with QGIS or OSGeo4W, lets scripts read the data.
- Plugins live in `%APPDATA%\GEOX\GEOX\plugins\<id>`.

**Safety:** a plugin runs programs with your Windows rights. GEOX's read-only protection covers GEOX's own
editing and tools; a plugin's code is outside it. Install only plugins you trust. For each layer, plugins
are told whether it is in a read-only database (`{layer.readonly}`, `LayerInfo::readOnly`).

## plugin.json

```json
{
  "id": "my.buffer-tools",
  "name": "My Buffer Tools",
  "version": "1.0.0",
  "author": "Your name",
  "description": "What it does",
  "homepage": "https://...",
  "minGeoxVersion": "0.20.0",
  "native": "my_plugin.dll",
  "commands": [
    {
      "id": "buffer",
      "label": "Quick Buffer",
      "tooltip": "Buffer the current layer",
      "icon": "buffer.svg",
      "run": "python",
      "script": "buffer.py",
      "needsLayer": true,
      "params": [
        { "name": "distance", "label": "Distance", "type": "double", "default": 10 },
        { "name": "out", "label": "Output", "type": "file_save", "filter": "GeoPackage (*.gpkg)", "default": "{temp}\\buffer.gpkg" }
      ],
      "args": ["{layer.source}", "{layer.layer}", "{param:distance}", "{param:out}"],
      "addOutput": "{param:out}"
    }
  ]
}
```

| Key | Meaning |
|---|---|
| `id` | Letters, digits, `.`, `_`, `-`. Also the folder name. |
| `native` | Optional C++ DLL in the folder. |
| `commands[].run` | `python`, `powershell`, `cmd` (batch file) or `exe` (the script is the program). |
| `commands[].script` | A file in the plugin folder (paths with `..` are refused). It runs in the plugin folder. |
| `commands[].params[].type` | `text`, `int`, `double`, `bool`, `choice` (with `choices`), `layer`, `file_open`, `file_save`, `folder`. |
| `commands[].addOutput` | A file added to the map when the command ends with exit code 0. |

## Placeholders (in `args`, `addOutput` and parameter defaults)

| Placeholder | Value |
|---|---|
| `{layer.name}` `{layer.source}` `{layer.layer}` `{layer.crs}` | The layer chosen in Contents (never with a password) |
| `{layer.selection}` | Its selected ObjectIDs: `4,9,12` |
| `{layer.readonly}` | `true` when it is in a read-only database |
| `{map.crs}` `{map.extent}` | `xmin,ymin,xmax,ymax` in the map's system |
| `{project.folder}` `{plugin.folder}` `{temp}` | Folders |
| `{param:name}` | What the user entered; a `layer` parameter gives `source|layer` |

The program also gets `GEOX_PLUGIN_FOLDER` and `GEOX_VERSION` in its environment. What it prints is shown
when it ends; exit code 0 means success.

## C++ plugins

Build the DLL with the same compiler (MSVC 2022, x64) and Qt (6.8) as GEOX. See the example in
`plugins/examples/hello-cpp` (the CMake option `GEOX_BUILD_EXAMPLE_PLUGINS` builds it next to `GEOX.exe`).

```cpp
class MyPlugin : public QObject, public geox::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID GEOX_PLUGIN_IID)
    Q_INTERFACES(geox::Plugin)
public:
    void initialize(geox::Host *host) override
    {
        host->addCommand("hello", "Hello", "Says hello", {}, [host] { host->message("Hello"); });
    }
};
```

`geox::Host` gives: `addCommand`, `addPane`, `layers()` (name, source, layer, CRS, selected ObjectIDs,
read-only), `currentLayer()`, `mapCrs()`, `mapExtent()`, `addLayer()`, `message()`, `pluginFolder()`,
`mainWindow()`.

## Examples

- `plugins/examples/selection-to-csv`: Python add-in, writes the selected ObjectIDs to a CSV file.
- `plugins/examples/hello-cpp`: C++ plugin with a button and a pane.

Both ship with GEOX in `plugin-examples\`. To try one, zip its folder and install the ZIP.

## Not yet

A Python console and a Python API inside GEOX (like PyQGIS), and an online plugin repository.
