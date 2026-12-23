#pragma once

#include <QColor>
#include <QObject>

class QWindow;

// Gives every top-level window on Windows a dark native frame that matches
// the app: a dark title bar with light caption buttons, the caption in the
// window's frameColor (or its background colour), and a quiet border.
//
// Windows draws the frame, not Qt Quick, so this sets DWM attributes on each
// window as it is shown, and again when Windows reports a theme change
// (Qt resets the dark-mode flag to the system setting then).
class WindowsFrame : public QObject
{
    Q_OBJECT

public:
    // Installs the styler on the application. Does nothing off Windows.
    static void install();

    // The caption colour for a window: its "frameColor" property when set,
    // else a QQuickWindow's background colour, else invalid.
    static QColor captionColor(const QWindow *window);
    // A border a step lighter than the caption, so the window edge reads
    // against a dark desktop without a bright line.
    static QColor borderColor(const QColor &caption);

    static void apply(QWindow *window);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    using QObject::QObject;
};
