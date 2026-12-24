// Agent profile images (AgentStore): kept in this profile only, cropped to a
// circle so every renderer shows a round portrait, refused for anything that
// isn't an image or a saved Agent, and removed with the Agent.
#include "App/Domains/Agent/agent_store.h"

#include <QDir>
#include <QFile>
#include <QImage>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

namespace
{
const QString agentId = QStringLiteral("0f428e2e-c741-4142-b3c0-ee1ab7172cb8");
}

class AgentAvatarTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_profile;

    QString write(const QString &name, const QImage &image)
    {
        const QString path = QDir(m_profile.path()).filePath(name);
        image.save(path);
        return path;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_profile.isValid());
        qputenv("ARCHIVIST_PROFILE_DIR", m_profile.path().toUtf8());
    }

    void aChosenImageBecomesACircularPortraitInTheProfile()
    {
        AgentStore store;
        QSignalSpy changed(&store, &AgentStore::avatarsChanged);
        QImage wide(600, 300, QImage::Format_RGB32);
        wide.fill(Qt::red);
        const QString source = write(QStringLiteral("wide.png"), wide);

        QCOMPARE(store.avatarUrl(agentId), QString());
        const QVariantMap result = store.setAvatar(agentId, QUrl::fromLocalFile(source).toString());
        QVERIFY2(result.value(QStringLiteral("ok")).toBool(), qPrintable(result.value(QStringLiteral("message")).toString()));
        QCOMPARE(changed.count(), 1);

        const QString stored = QDir(m_profile.path()).filePath(QStringLiteral("agent-avatars/") + agentId + QStringLiteral(".png"));
        const QImage portrait(stored);
        QCOMPARE(portrait.size(), QSize(256, 256));
        // Outside the circle is transparent, the middle is the image.
        QCOMPARE(qAlpha(portrait.pixel(0, 0)), 0);
        QCOMPARE(qAlpha(portrait.pixel(255, 255)), 0);
        QCOMPARE(portrait.pixelColor(128, 128).red(), 255);
        QCOMPARE(qAlpha(portrait.pixel(128, 128)), 255);

        // The URL changes with each change, so a portrait reloads.
        const QString first = store.avatarUrl(agentId);
        QVERIFY(first.startsWith(QStringLiteral("file:")));
        store.setAvatar(agentId, source);
        QVERIFY(store.avatarUrl(agentId) != first);

        store.clearAvatar(agentId);
        QVERIFY(!QFile::exists(stored));
        QCOMPARE(store.avatarUrl(agentId), QString());
    }

    void refusesWhatIsntAnImageOrASavedAgent()
    {
        AgentStore store;
        QFile text(QDir(m_profile.path()).filePath(QStringLiteral("notes.png")));
        QVERIFY(text.open(QIODevice::WriteOnly));
        text.write("not an image");
        text.close();

        QVERIFY(!store.setAvatar(agentId, text.fileName()).value(QStringLiteral("ok")).toBool());
        QImage square(64, 64, QImage::Format_RGB32);
        square.fill(Qt::blue);
        const QString image = write(QStringLiteral("square.png"), square);
        // No id, or one that would name a path, stores nothing.
        QVERIFY(!store.setAvatar(QString(), image).value(QStringLiteral("ok")).toBool());
        QVERIFY(!store.setAvatar(QStringLiteral("../../escape"), image).value(QStringLiteral("ok")).toBool());
        QVERIFY(!QDir(m_profile.path()).exists(QStringLiteral("agent-avatars/../../escape.png")));
    }

    void aNewAgentsPreviewIsNotStoredWithAnyAgent()
    {
        AgentStore store;
        store.clearAvatar(agentId);
        QImage square(64, 64, QImage::Format_RGB32);
        square.fill(Qt::green);
        const QVariantMap preview = store.previewAvatar(write(QStringLiteral("preview.png"), square));
        QVERIFY(preview.value(QStringLiteral("ok")).toBool());
        QVERIFY(!preview.value(QStringLiteral("url")).toString().contains(QStringLiteral("agent-avatars")));
        QVERIFY(!QDir(QDir(m_profile.path()).filePath(QStringLiteral("agent-avatars"))).exists(agentId + QStringLiteral(".png")));
    }
};

QTEST_GUILESS_MAIN(AgentAvatarTest)
#include "agent_avatar_test.moc"
