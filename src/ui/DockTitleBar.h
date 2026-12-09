#pragma once

#include <QWidget>

class QDockWidget;
class QLabel;
class QToolButton;

namespace cartova {

// GEOX pane title bar: the title in full (never clipped by the font's height), and float / close
// buttons. Double-click floats or docks the pane, like the standard title bar.
class DockTitleBar : public QWidget {
    Q_OBJECT
public:
    explicit DockTitleBar(QDockWidget *dock);
    static void install(QWidget *mainWindow); // every QDockWidget of the window
    void refreshTheme();

protected:
    void mouseDoubleClickEvent(QMouseEvent *e) override;

private:
    QDockWidget *m_dock;
    QLabel *m_title;
    QToolButton *m_float, *m_close;
};

} // namespace cartova
