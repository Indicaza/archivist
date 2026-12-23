#include "App/Services/windows_frame.h"

#include <QEvent>
#include <QGuiApplication>
#include <QPlatformSurfaceEvent>
#include <QQuickWindow>
#include <QWindow>

#if defined(Q_OS_WIN)
#include <windows.h>
#include <dwmapi.h>
#endif

namespace {
#if defined(Q_OS_WIN)
// Named in newer SDKs only. 20 is the dark-mode flag from Windows 10 20H1;
// the colour attributes need Windows 11 and are ignored before it.
constexpr DWORD kUseImmersiveDarkMode = 20;
constexpr DWORD kBorderColor = 34;
constexpr DWORD kCaptionColor = 35;
constexpr DWORD kTextColor = 36;

COLORREF colorRef(const QColor &color)
{
    return RGB(color.red(), color.green(), color.blue());
}
#endif

// Text on the caption, a little softer than white like the app's own text.
const QColor kCaptionText(0xe3, 0xdf, 0xd7);
} // namespace

void WindowsFrame::install()
{
#if defined(Q_OS_WIN)
    auto *styler = new WindowsFrame(qApp);
    qApp->installEventFilter(styler);
#endif
}

QColor WindowsFrame::captionColor(const QWindow *window)
{
    if (!window) {
        return {};
    }
    const QVariant frame = window->property("frameColor");
    if (frame.isValid()) {
        const QColor color = frame.value<QColor>();
        if (color.isValid()) {
            return color;
        }
    }
    if (const auto *quick = qobject_cast<const QQuickWindow *>(window)) {
        return quick->color();
    }
    return {};
}

QColor WindowsFrame::borderColor(const QColor &caption)
{
    return caption.isValid() ? caption.lighter(170) : QColor();
}

void WindowsFrame::apply(QWindow *window)
{
#if defined(Q_OS_WIN)
    // Only the native Windows platform has an HWND behind winId().
    if (!window || !window->isTopLevel() || !window->handle()
        || QGuiApplication::platformName() != QLatin1String("windows")) {
        return;
    }
    const auto hwnd = reinterpret_cast<HWND>(window->winId());
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, kUseImmersiveDarkMode, &dark, sizeof(dark));
    const QColor caption = captionColor(window);
    if (caption.isValid()) {
        const COLORREF captionRef = colorRef(caption);
        const COLORREF borderRef = colorRef(borderColor(caption));
        const COLORREF textRef = colorRef(kCaptionText);
        DwmSetWindowAttribute(hwnd, kCaptionColor, &captionRef, sizeof(captionRef));
        DwmSetWindowAttribute(hwnd, kBorderColor, &borderRef, sizeof(borderRef));
        DwmSetWindowAttribute(hwnd, kTextColor, &textRef, sizeof(textRef));
    }
#else
    Q_UNUSED(window);
#endif
}

bool WindowsFrame::eventFilter(QObject *watched, QEvent *event)
{
    auto *window = qobject_cast<QWindow *>(watched);
    if (!window) {
        return QObject::eventFilter(watched, event);
    }
    switch (event->type()) {
    case QEvent::PlatformSurface:
        if (static_cast<QPlatformSurfaceEvent *>(event)->surfaceEventType()
            == QPlatformSurfaceEvent::SurfaceCreated) {
            apply(window);
        }
        break;
    case QEvent::Show:
    case QEvent::ThemeChange:
        apply(window);
        break;
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}
