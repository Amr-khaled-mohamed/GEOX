#pragma once

#include <QHash>
#include <QWidget>
#include <functional>

class QComboBox;
class QGridLayout;
class QToolButton;
class QVBoxLayout;

namespace cartova {

// The Basemap gallery of the Map tab (like ArcGIS Pro): a picture of each basemap with its name,
// grouped by kind, with an "All / Imagery / Streets / ..." filter. The pictures are small renders
// of each service over a city centre, made in the background and cached on disk.
class BasemapGallery : public QWidget {
    Q_OBJECT
public:
    BasemapGallery(std::function<QString()> currentId, QWidget *parent = nullptr);
    void refresh(); // current basemap and theme

Q_SIGNALS:
    void basemapChosen(const QString &id); // empty = No Basemap
    void customRequested();

protected:
    void showEvent(QShowEvent *e) override;

private:
    void rebuild();
    void loadThumbnails();

    std::function<QString()> m_current;
    QComboBox *m_filter;
    QVBoxLayout *m_sections;
    QWidget *m_host;
    QHash<QString, QToolButton *> m_tiles;
    QHash<QString, QImage> m_thumbs;
    bool m_loading = false;
};

} // namespace cartova
