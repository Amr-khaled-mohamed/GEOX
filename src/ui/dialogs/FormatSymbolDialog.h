#pragma once

#include <QColor>
#include <QJsonObject>
#include <QDialog>
#include <QVector>

#include "symbology/StyleLibrary.h"

class QComboBox;
class QDoubleSpinBox;
class QTimer;
class QLabel;
class QLineEdit;
class QListWidget;
class QSlider;
class QTabWidget;
class QToolButton;

namespace cartova {

// One symbol as Cartova draws it (polygons: fill + outline; lines: colour + width; points: colour + size).
struct SymbolStyle {
    QColor fill;
    QColor outline;
    double width = 1.0;  // outline / line width, points
    int fillAlpha = 255; // polygons; 0 = hollow
    double size = 7.0;   // point marker size, points
    QJsonObject cim;     // an ArcGIS Pro symbol chosen from a style (drawn as Pro does); empty = simple
    QString cimName;     // its name, e.g. "Highway" (ArcGIS Pro)
};

// Format Symbol (Pro): a Gallery of named symbols for the geometry type (plus the user's
// Favorites) and a Properties page with a live preview.
class FormatSymbolDialog : public QDialog {
    Q_OBJECT
public:
    enum class Kind { Point, Line, Polygon };
    FormatSymbolDialog(Kind kind, const SymbolStyle &initial, const QString &title, QWidget *parent = nullptr);
    SymbolStyle style() const { return m_style; }

    static QIcon patch(Kind kind, const SymbolStyle &s, int w = 40, int h = 28);

private:
    void fillGallery();
    void loadProperties();
    void updatePreview();
    void saveFavorite();
    void loadProStyle(int comboIndex); // read a style (in the background) and list its symbols
    void filterPro();                  // category + search
    void choosePro(int row);

    Kind m_kind;
    SymbolStyle m_style;
    bool m_loading = false;
    QTabWidget *m_tabs;
    QLineEdit *m_search;
    QListWidget *m_gallery;
    QToolButton *m_fillBtn, *m_outlineBtn;
    QDoubleSpinBox *m_width, *m_size;
    QSlider *m_alpha;
    QLabel *m_preview;
    // ArcGIS Pro styles
    QComboBox *m_styleCombo = nullptr, *m_catCombo = nullptr;
    QLineEdit *m_proSearch = nullptr;
    QListWidget *m_proList = nullptr;
    QLabel *m_proStatus = nullptr, *m_cimNote = nullptr;
    QVector<styles::StyleItem> m_proItems; // symbols of the chosen style for this geometry
    QTimer *m_previewTimer = nullptr;
    int m_previewNext = 0;
};

} // namespace cartova
