cmake_minimum_required(VERSION 3.24)

project(GEOX VERSION 0.20.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Svg Concurrent)
find_package(unofficial-sqlite3 CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(GDAL CONFIG REQUIRED)
find_package(PROJ CONFIG REQUIRED)
find_package(PostgreSQL REQUIRED)

if(MSVC)
    add_compile_options(/W4 /permissive- /utf-8 /Zc:__cplusplus)
endif()

add_executable(cartova WIN32
    app/main.cpp
    app/selftest.cpp
    app/dbtest.cpp
    app/topotest.cpp
    app/plugintest.cpp
    src/plugins/PluginApi.h
    src/plugins/PluginManager.h
    src/plugins/PluginManager.cpp
    src/ui/dialogs/PluginDialogs.h
    src/ui/dialogs/PluginDialogs.cpp
    src/core/CommandRegistry.h
    src/core/CommandRegistry.cpp
    src/core/Project.h
    src/core/Crs.h
    src/core/Crs.cpp
    src/edit/Sketch.h
    src/edit/Sketch.cpp
    src/edit/EditSession.h
    src/edit/VertexEditor.h
    src/edit/Snapping.h
    src/edit/Snapping.cpp
    src/edit/Tracer.h
    src/edit/Tracer.cpp
    src/edit/VertexEditor.cpp
    src/edit/EditSession.cpp
    src/gp/GpTools.h
    src/gp/GpTools.cpp
    src/gp/ToolTypes.h
    src/gp/NativeTools.h
    src/gp/Environments.h
    src/gp/NativeCommon.h
    src/gp/NativeTools.cpp
    src/gp/Environments.cpp
    src/gp/NativeAnalysis.cpp
    src/gp/NativeManagement.cpp
    src/gp/NativeMore.cpp
    src/gp/NativeMoreTest.cpp
    src/gp/NativeConversionRaster.cpp
    src/gp/Georeference.h
    src/gp/Georeference.cpp
    src/core/Project.cpp
    src/core/Bookmarks.h
    src/core/Bookmarks.cpp
    src/core/ProjectFiles.h
    src/core/ProjectFiles.cpp
    src/edit/Validator.h
    src/edit/Expression.h
    src/edit/Expression.cpp
    src/edit/Validator.cpp
    src/gdb/GdbManager.h
    src/gdb/GdbManager.cpp
    src/gdb/WriteBack.h
    src/gdb/WriteBack.cpp
    src/data/Subtypes.h
    src/data/Subtypes.cpp
    src/db/Credentials.h
    src/db/Credentials.cpp
    src/db/PgConnection.h
    src/db/PgConnection.cpp
    src/db/Enterprise.h
    src/db/Enterprise.cpp
    src/db/EditListener.h
    src/db/EditListener.cpp
    src/ui/panes/AttributesPane.h
    src/ui/panes/AttributesPane.cpp
    src/ui/dialogs/GdbDialogs.h
    src/ui/dialogs/BackupDialogs.h
    src/ui/dialogs/ScheduledBackupsDialog.h
    src/db/BackupScheduler.h
    src/core/ShapeTemplates.h
    src/ui/dialogs/FormatSymbolDialog.h
    src/ui/dialogs/FormatSymbolDialog.cpp
    src/ui/panes/ModifyFeaturesPane.h
    src/ui/panes/ClipToolPane.h
    src/ui/panes/NotebookPane.h
    src/ui/dialogs/PasteSpecialDialog.h
    src/review/Reviewer.h
    src/symbology/CimImport.h
    src/symbology/CimImport.cpp
    src/ui/panes/ReviewerPane.h
    src/ui/panes/ReviewerPane.cpp
    src/review/Reviewer.cpp
    src/review/ReviewerInternal.h
    src/review/Topology.cpp
    src/core/SafeOverwrite.h
    src/core/SafeOverwrite.cpp
    src/review/ReviewStore.h
    src/review/ReviewStore.cpp
    src/ui/panes/ModifyFeaturesPane.cpp
    src/ui/panes/ClipToolPane.cpp
    src/ui/panes/NotebookPane.cpp
    src/ui/dialogs/PasteSpecialDialog.cpp
    src/ui/dialogs/BackupDialogs.cpp
    src/ui/dialogs/ScheduledBackupsDialog.cpp
    src/db/BackupScheduler.cpp
    src/core/ShapeTemplates.cpp
    src/ui/dialogs/StartPage.h
    src/ui/dialogs/StartPage.cpp
    src/db/PgBackup.h
    src/db/PgBackup.cpp
    src/ui/dialogs/GdbDialogs.cpp
    src/ui/dialogs/DatabaseDialogs.h
    src/ui/dialogs/DatabaseDialogs.cpp
    src/data/GdalEnv.h
    src/data/GdalEnv.cpp
    src/data/DatasetInspector.h
    src/data/DatasetInspector.cpp
    src/data/AttributeSource.h
    src/data/AttributeSource.cpp
    src/data/Basemaps.h
    src/data/Basemaps.cpp
    src/data/VectorLayer.h
    src/data/VectorLayer.cpp
    src/data/RasterLayer.h
    src/data/RasterLayer.cpp
    src/map/MapLayer.h
    src/map/MapDocument.h
    src/map/MapDocument.cpp
    src/map/MapCanvas.h
    src/map/MapCanvas.cpp
    src/ui/Theme.h
    src/ui/Theme.cpp
    src/ui/DockTitleBar.h
    src/ui/DockTitleBar.cpp
    src/ui/Motion.h
    src/ui/Motion.cpp
    src/ui/EmptyState.h
    src/ui/EmptyState.cpp
    src/ui/Ribbon.h
    src/ui/Ribbon.cpp
    src/ui/CommandSearch.h
    src/ui/CommandSearch.cpp
    src/ui/MapView.h
    src/ui/MapView.cpp
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
    src/ui/panes/ContentsPane.h
    src/ui/panes/ContentsPane.cpp
    src/ui/panes/CatalogPane.h
    src/ui/panes/CatalogPane.cpp
    src/ui/dialogs/ShortcutsDialog.h
    src/ui/dialogs/ShortcutsDialog.cpp
    src/ui/dialogs/LayerPickerDialog.h
    src/ui/dialogs/LayerPickerDialog.cpp
    src/ui/dialogs/CrsPickerDialog.h
    src/ui/dialogs/CrsPickerDialog.cpp
    src/ui/panes/SymbologyPane.h
    src/ui/panes/SymbologyPane.cpp
    src/ui/panes/GeoprocessingPane.h
    src/ui/panes/GeoprocessingPane.cpp
    src/ui/panes/BookmarksPane.h
    src/ui/panes/BookmarksPane.cpp
    src/ui/panes/ToolForm.h
    src/ui/panes/ToolForm.cpp
    src/ui/panes/AttributeTablePane.h
    src/ui/panes/AttributeTablePane.cpp
    src/ui/panes/IdentifyPane.h
    src/ui/panes/IdentifyPane.cpp
    src/ui/panes/CreateFeaturesPane.h
    src/ui/panes/CreateFeaturesPane.cpp
    src/ui/panes/GeoreferencePane.h
    src/ui/panes/GeoreferencePane.cpp
    src/ui/dialogs/SelectByAttributesDialog.h
    src/ui/dialogs/SelectByAttributesDialog.cpp
    src/symbology/Cim.h
    src/symbology/Cim.cpp
    src/symbology/StyleLibrary.h
    src/symbology/StyleLibrary.cpp
    src/core/CrashHandler.h
    src/core/CrashHandler.cpp
    src/map/TileLayer.h
    src/map/TileLayer.cpp
    src/ui/LoadingGate.h
    src/ui/LoadingGate.cpp
    src/ui/BasemapGallery.h
    src/ui/BasemapGallery.cpp
    src/ui/dialogs/EnvironmentsDialog.h
    src/ui/dialogs/EnvironmentsDialog.cpp
    src/ui/dialogs/SelectByLocationDialog.h
    src/ui/dialogs/SelectByLocationDialog.cpp
    src/ui/dialogs/DataDesignDialog.h
    src/ui/dialogs/DataDesignDialog.cpp
    resources/cartova.qrc
    resources/app.rc
)

set_target_properties(cartova PROPERTIES OUTPUT_NAME GEOX)
target_include_directories(cartova PRIVATE src)
# Release builds also write GEOX.pdb (kept with the build, not installed): crash reports then name
# the GEOX functions in their call stack.
if(MSVC)
    target_compile_options(cartova PRIVATE $<$<CONFIG:Release>:/Zi>)
    target_link_options(cartova PRIVATE $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF>)
endif()
target_link_libraries(cartova PRIVATE Qt6::Widgets Qt6::Svg Qt6::Concurrent GDAL::GDAL PROJ::proj PostgreSQL::PostgreSQL Advapi32 Dbghelp unofficial::sqlite3::sqlite3 ZLIB::ZLIB)
target_compile_definitions(cartova PRIVATE
    CARTOVA_VERSION="${PROJECT_VERSION}"
    QT_NO_KEYWORDS
)

# GDAL and PROJ need their data files (coordinate systems, driver resources) at run time.
# They are copied next to the executable under share/ and located by gdal::initialize().
if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
    set(_vcpkg_share "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share")
    add_custom_command(TARGET cartova POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${_vcpkg_share}/gdal" "$<TARGET_FILE_DIR:cartova>/share/gdal"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${_vcpkg_share}/proj" "$<TARGET_FILE_DIR:cartova>/share/proj"
        COMMENT "Copying GDAL and PROJ data files"
        VERBATIM)
endif()

# Example plugins (docs/PLUGINS.md). The C++ example is built with GEOX's compiler and Qt and placed
# next to GEOX.exe in plugin-examples/; --plugin-test loads it.
option(GEOX_BUILD_EXAMPLE_PLUGINS "Build the example C++ plugin" ON)
if(GEOX_BUILD_EXAMPLE_PLUGINS)
    add_library(geox_hello_plugin MODULE plugins/examples/hello-cpp/HelloPlugin.cpp src/plugins/PluginApi.h)
    target_include_directories(geox_hello_plugin PRIVATE src)
    target_link_libraries(geox_hello_plugin PRIVATE Qt6::Widgets)
    target_compile_definitions(geox_hello_plugin PRIVATE QT_NO_KEYWORDS)
    set_target_properties(geox_hello_plugin PROPERTIES
        PREFIX ""
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugin-examples/hello-cpp"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugin-examples/hello-cpp")
    add_custom_command(TARGET geox_hello_plugin POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/plugins/examples/hello-cpp/plugin.json" "$<TARGET_FILE_DIR:geox_hello_plugin>/plugin.json"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/plugins/examples/selection-to-csv" "${CMAKE_BINARY_DIR}/plugin-examples/selection-to-csv"
        VERBATIM)
    add_dependencies(cartova geox_hello_plugin)
endif()
