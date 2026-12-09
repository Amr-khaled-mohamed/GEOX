#pragma once

#include <QWidget>

class QLabel;
class QPushButton;
class QVBoxLayout;

namespace cartova {

// GEOX empty state: an illustration (resources/illustrations, recoloured for the dark theme),
// a short title, one sentence that says what to do next, and at most one primary action.
class EmptyState : public QWidget {
    Q_OBJECT
public:
    EmptyState(const QString &illustration, const QString &title, const QString &text, QWidget *parent = nullptr);
    QPushButton *addAction(const QString &text, bool primary);
    void setTexts(const QString &title, const QString &text);
    void setIllustration(const QString &illustration);
    void refreshTheme(); // re-render the illustration after a theme change
    void setIllustrationWidth(int w);

    // Illustration pixmap (dark theme: navy lines become light, ice surfaces become mid navy).
    static QPixmap illustration(const QString &name, int width, qreal dpr = 2.0);

private:
    QString m_illustration;
    int m_width = 200;
    QLabel *m_image, *m_title, *m_text;
    QVBoxLayout *m_layout;
    QWidget *m_buttons;
};

// The splash screen: navy gradient, contour lines, the swoosh and the GEOX logo (brand kit).
class Splash : public QWidget {
    Q_OBJECT
public:
    Splash();
    void finish(QWidget *next); // fades out once `next` is shown
    void setMessage(const QString &text); // what is loading now

protected:
    void paintEvent(QPaintEvent *) override;

private:
    qreal m_sweep = 0;
    QString m_message;
};

} // namespace cartova
