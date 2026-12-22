#include "App/Services/windows_frame.h"

#include <QQuickWindow>
#include <QTest>

// Which colours the dark Windows frame takes. The DWM calls themselves only
// run on the native Windows platform; this checks the choices behind them.
class WindowsFrameTest : public QObject
{
    Q_OBJECT

private slots:
    void captionFollowsTheWindowBackground()
    {
        QQuickWindow window;
        window.setColor(QColor(QStringLiteral("#171613")));
        QCOMPARE(WindowsFrame::captionColor(&window), QColor(QStringLiteral("#171613")));
    }

    void frameColorPropertyWins()
    {
        QQuickWindow window;
        window.setColor(QColor(QStringLiteral("#171613")));
        window.setProperty("frameColor", QColor(QStringLiteral("#151411")));
        QCOMPARE(WindowsFrame::captionColor(&window), QColor(QStringLiteral("#151411")));
    }

    void plainWindowWithoutColourHasNoCaption()
    {
        QWindow window;
        QVERIFY(!WindowsFrame::captionColor(&window).isValid());
        QVERIFY(!WindowsFrame::captionColor(nullptr).isValid());
    }

    void borderIsAQuietStepLighter()
    {
        const QColor caption(QStringLiteral("#151411"));
        const QColor border = WindowsFrame::borderColor(caption);
        QVERIFY(border.lightness() > caption.lightness());
        QVERIFY(border.lightness() < 64); // still dark, never a bright line
        QVERIFY(!WindowsFrame::borderColor(QColor()).isValid());
    }

    void applyingToAShownWindowIsSafeOnAnyPlatform()
    {
        WindowsFrame::install();
        QQuickWindow window;
        window.setColor(Qt::black);
        window.resize(200, 120);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        WindowsFrame::apply(&window);
        WindowsFrame::apply(nullptr);
    }
};

QTEST_MAIN(WindowsFrameTest)
#include "windows_frame_test.moc"
