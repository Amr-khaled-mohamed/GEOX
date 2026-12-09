#pragma once

#include <QDialog>

class QComboBox;
class QLabel;
class QListWidget;
class QPlainTextEdit;

namespace cartova {

class MapDocument;

// Select By Attributes (Map ▸ Selection), Pro-style: input layer, selection type,
// a WHERE clause built from fields / operators / values, Verify and Apply.
class SelectByAttributesDialog : public QDialog {
    Q_OBJECT
public:
    SelectByAttributesDialog(MapDocument *doc, int layerIndex, QWidget *parent = nullptr);

private:
    void layerChanged();
    void fieldChanged();
    void insertText(const QString &text);
    bool apply(bool close);

    MapDocument *m_doc;
    QComboBox *m_layer;
    QComboBox *m_mode;
    QListWidget *m_fields;
    QListWidget *m_values;
    QPlainTextEdit *m_where;
    QLabel *m_status;
};

} // namespace cartova
