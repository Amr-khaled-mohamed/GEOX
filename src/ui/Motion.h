#pragma once

#include <QPoint>
#include <QString>
#include <QWidget>

class QStackedWidget;

namespace cartova {

// GEOX motion (docs/UI_GUIDE.md): 150-250 ms, ease-out, forward-moving and slightly diagonal
// (echoing the italic X). Everything is skipped when "Reduce Motion" is on (View tab), and the
// setting starts from Windows' own "Show animations" choice.
namespace Motion {
bool enabled();
void setEnabled(bool on);
void suspend(); // this session only (automated captures and tests): no animations, nothing saved

constexpr int kFast = 150, kNormal = 200, kSlow = 250;

// Fades a widget in (opacity 0 -> 1).
void fadeIn(QWidget *w, int ms = kNormal);
// Fades in while moving from `offset` to its place (default: from bottom-left, diagonal).
void slideIn(QWidget *w, QPoint offset = QPoint(-14, 10), int ms = kSlow);
// Switches a stacked widget page with a fade + short diagonal slide.
void switchPage(QStackedWidget *stack, int index);
// Fades a top-level window in (window opacity).
void fadeInWindow(QWidget *window, int ms = kSlow);
} // namespace Motion

// A short notification over the map ("Edits saved", "Buffer completed"): slides in diagonally,
// stays a few seconds, fades out. Never blocks and never takes focus.
class Toast : public QWidget {
    Q_OBJECT
public:
    enum class Kind { Info, Success, Warning, Error };
    static void show(QWidget *host, const QString &text, Kind kind = Kind::Info, int ms = 3200);

private:
    Toast(QWidget *host, const QString &text, Kind kind);
    void place();
    bool eventFilter(QObject *o, QEvent *e) override;
    QWidget *m_host;
};

} // namespace cartova
