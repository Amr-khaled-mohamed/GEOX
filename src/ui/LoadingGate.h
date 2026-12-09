#pragma once

#include <QWidget>
#include <functional>

class QLabel;
class QProgressBar;
class QPushButton;
class QTimer;

namespace cartova {

// A full-window "Opening project" screen shown while a project's layers and the first basemap
// tiles load. Input to the window is blocked until everything is ready (or the user chooses
// Continue after a long wait), so nothing can be clicked half-loaded.
class LoadingGate : public QWidget {
    Q_OBJECT
public:
    struct Progress {
        int pendingLayers = 0;
        int pendingTiles = 0;
    };
    LoadingGate(QWidget *window, const QString &title, std::function<Progress()> progress);
    ~LoadingGate() override;

protected:
    void paintEvent(QPaintEvent *) override;
    bool eventFilter(QObject *obj, QEvent *ev) override;

private:
    void poll();
    void finish();

    std::function<Progress()> m_progress;
    QLabel *m_title, *m_status;
    QProgressBar *m_bar;
    QPushButton *m_continue;
    QTimer *m_timer;
    int m_maxLayers = 0, m_maxTiles = 0, m_quietTicks = 0, m_ticks = 0;
    bool m_finishing = false;
};

} // namespace cartova
