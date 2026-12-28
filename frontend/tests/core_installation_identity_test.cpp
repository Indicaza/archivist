#include "Core/Support/installation_identity.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

// How a packaged build decides which profile is its own
// (installation_identity.h). Pure: every input is given, nothing is read
// from this machine's profile.
using namespace InstallationIdentity;

class InstallationIdentityTest : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;

    static QByteArray identity(const QString &channel, const QJsonObject &profile, const QJsonObject &extra = {})
    {
        QJsonObject o{{QStringLiteral("format"), QStringLiteral("archivist-installation/1")},
                      {QStringLiteral("installationId"), channel.left(4) + QStringLiteral("-test-0001")},
                      {QStringLiteral("channel"), channel},
                      {QStringLiteral("profile"), profile}};
        for (auto it = extra.begin(); it != extra.end(); ++it) {
            o.insert(it.key(), it.value());
        }
        return QJsonDocument(o).toJson();
    }

    Inputs inputs(const QByteArray &bytes, const QProcessEnvironment &env = {}) const
    {
        Inputs in;
        in.guardCompiled = true;
        in.identityFile = m_dir.filePath(QStringLiteral("installs/stab-test-0001/archivist-installation.json"));
        in.identityExists = !bytes.isEmpty();
        in.identityBytes = bytes;
        in.environment = env;
        in.systemDataDirectory = m_dir.filePath(QStringLiteral("system"));
        in.processAlive = [](qint64 pid) { return pid == 4242; };
        return in;
    }

    QJsonObject directory(const QString &name) const
    {
        return {{QStringLiteral("mode"), QStringLiteral("directory")}, {QStringLiteral("path"), m_dir.filePath(name)}};
    }

    static QString valueOf(const Decision &d, const QString &name)
    {
        QString value = QStringLiteral("<unchanged>");
        for (const auto &change : d.environment) {
            if (change.first == name) {
                value = change.second;
            }
        }
        return value;
    }

    void writeMarker(const QString &profile, qint64 pid, const QString &operation)
    {
        QDir().mkpath(m_dir.filePath(profile));
        QFile f(QDir(m_dir.filePath(profile)).filePath(QString::fromLatin1(maintenanceMarker)));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QJsonDocument(QJsonObject{{QStringLiteral("pid"), pid}, {QStringLiteral("operation"), QStringLiteral("upgrading")},
                                          {QStringLiteral("forgeOperation"), operation}}).toJson());
    }

    void setStable(const QString &id)
    {
        QVERIFY(QDir().mkpath(m_dir.filePath(QStringLiteral("registry"))));
        QVERIFY(QDir().mkpath(m_dir.filePath(QStringLiteral("installs/stab-test-0001"))));
        QFile file(m_dir.filePath(QStringLiteral("registry/channels.json")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(QJsonObject{{QStringLiteral("format"), QStringLiteral("forge-channels/1")},
                                              {QStringLiteral("stable"), id}}).toJson());
    }

private slots:
    void setOwner(const QString &profile, const QString &home)
    {
        QVERIFY(QDir().mkpath(m_dir.filePath(profile)));
        QFile file(m_dir.filePath(profile + QStringLiteral("/forge-owner.json")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(QJsonObject{{QStringLiteral("format"), QStringLiteral("forge-owner/1")},
                                              {QStringLiteral("home"), home}}).toJson());
    }

    void init()
    {
        setStable(QStringLiteral("stab-test-0001"));
        for (const auto &profile : {QStringLiteral("system"), QStringLiteral("migration"), QStringLiteral("shared")}) {
            setOwner(profile, QFileInfo(m_dir.path()).canonicalFilePath());
        }
    }

    void activeStableNeedsItsOwnProfile()
    {
        const auto in = inputs(identity(QStringLiteral("stable"), directory(QStringLiteral("shared"))));
        QCOMPARE(decide(in).outcome, Outcome::Applied);
        QTemporaryDir other;
        QVERIFY(other.isValid());
        setOwner(QStringLiteral("shared"), other.path());
        QCOMPARE(decide(in).outcome, Outcome::Refused);
        QVERIFY(QFile::remove(m_dir.filePath(QStringLiteral("shared/forge-owner.json"))));
        QCOMPARE(decide(in).outcome, Outcome::Refused);
    }

    void formerStableRefusesLiveLaunches()
    {
        setStable(QStringLiteral("another-build"));
        auto in = inputs(identity(QStringLiteral("stable"), directory(QStringLiteral("shared"))));
        QCOMPARE(decide(in).outcome, Outcome::Refused);
        in.inspectionOnly = true;
        QCOMPARE(decide(in).outcome, Outcome::Applied);
        in.inspectionOnly = false;
        in.environment.insert(QStringLiteral("ARCHIVIST_PROFILE_DIR"), m_dir.filePath(QStringLiteral("shared")));
        QCOMPARE(decide(in).outcome, Outcome::Refused);
        in.environment.insert(QStringLiteral("ARCHIVIST_PROFILE_DIR"), m_dir.filePath(QStringLiteral("trial")));
        QCOMPARE(decide(in).outcome, Outcome::Applied);
        in.environment.insert(QStringLiteral("ARCHIVIST_DB_PATH"), m_dir.filePath(QStringLiteral("shared/archivist.db")));
        QCOMPARE(decide(in).outcome, Outcome::Refused);
        QVERIFY(QFile::remove(m_dir.filePath(QStringLiteral("registry/channels.json"))));
        QCOMPARE(decide(inputs(identity(QStringLiteral("stable"), directory(QStringLiteral("shared"))))).outcome, Outcome::Refused);
    }

    void preActivationRequiresMatchingMigration()
    {
        setStable(QStringLiteral("another-build"));
        auto in = inputs(identity(QStringLiteral("stable"), directory(QStringLiteral("migration"))));
        QVERIFY(QDir().mkpath(m_dir.filePath(QStringLiteral("migration"))));
        QFile marker(m_dir.filePath(QStringLiteral("migration/forge-maintenance.json")));
        QVERIFY(marker.open(QIODevice::WriteOnly));
        marker.write(R"({"forgeOperation":"op-1","migrationBuild":"stab-test-0001"})");
        marker.close();
        in.environment.insert(QString::fromLatin1(maintenanceVariable), QStringLiteral("op-1"));
        QCOMPARE(decide(in).outcome, Outcome::Refused);
        in.upgradeDatabase = true;
        QCOMPARE(decide(in).outcome, Outcome::Applied);
        in.environment.insert(QString::fromLatin1(maintenanceVariable), QStringLiteral("op-other"));
        QCOMPARE(decide(in).outcome, Outcome::Refused);
    }

    void ordinaryBuildsAreUnchanged()
    {
        Inputs in = inputs({});
        in.guardCompiled = false;
        QCOMPARE(decide(in).outcome, Outcome::Unmanaged);
    }

    void packagedBuildWithoutIdentityRefusesUnlessTestProfile()
    {
        QCOMPARE(decide(inputs({})).outcome, Outcome::Refused);
        QProcessEnvironment env;
        env.insert(QStringLiteral("ARCHIVIST_PROFILE_DIR"), m_dir.filePath(QStringLiteral("t")));
        const Decision d = decide(inputs({}, env));
        QCOMPARE(d.outcome, Outcome::Applied);
        QCOMPARE(d.profileMode, QStringLiteral("test-profile"));
    }

    void damagedOrUnknownIdentitiesRefuse()
    {
        QCOMPARE(decide(inputs("{not json")).outcome, Outcome::Refused);
        QCOMPARE(decide(inputs(R"({"format":"archivist-installation/9","installationId":"exp-x-0001","channel":"experimental"})")).outcome, Outcome::Refused);
        QJsonObject bad = QJsonDocument::fromJson(identity(QStringLiteral("experimental"), directory(QStringLiteral("p")))).object();
        bad.insert(QStringLiteral("installationId"), QStringLiteral("../../etc"));
        QCOMPARE(decide(inputs(QJsonDocument(bad).toJson())).outcome, Outcome::Refused);
        QCOMPARE(decide(inputs(identity(QStringLiteral("nightly"), directory(QStringLiteral("p"))))).outcome, Outcome::Refused);
        QCOMPARE(decide(inputs(identity(QStringLiteral("experimental"), {{QStringLiteral("mode"), QStringLiteral("directory")},
                                                                          {QStringLiteral("path"), QStringLiteral("relative/path")}}))).outcome,
                 Outcome::Refused);
    }

    void onlyStableMayUseTheSystemProfile()
    {
        const QJsonObject system{{QStringLiteral("mode"), QStringLiteral("system")}};
        QCOMPARE(decide(inputs(identity(QStringLiteral("experimental"), system))).outcome, Outcome::Refused);
        QCOMPARE(decide(inputs(identity(QStringLiteral("preview"), system))).outcome, Outcome::Refused);
        const Decision d = decide(inputs(identity(QStringLiteral("stable"), system)));
        QCOMPARE(d.outcome, Outcome::Applied);
        QCOMPARE(d.profileDirectory, m_dir.filePath(QStringLiteral("system")));
        QCOMPARE(valueOf(d, QStringLiteral("ARCHIVIST_PROFILE_DIR")), QStringLiteral("<unchanged>"));
    }

    void candidatesGetTheirOwnProfileAndNoCredentials()
    {
        QProcessEnvironment env;
        env.insert(QStringLiteral("OPENAI_API_KEY"), QStringLiteral("sk-synthetic"));
        env.insert(QStringLiteral("GITHUB_TOKEN"), QStringLiteral("synthetic"));
        env.insert(QStringLiteral("ARCHIVIST_RUNTIME_DIR"), m_dir.filePath(QStringLiteral("elsewhere")));
        env.insert(QStringLiteral("PATH"), QStringLiteral("/usr/bin"));
        const Decision d = decide(inputs(identity(QStringLiteral("experimental"), directory(QStringLiteral("exp"))), env));
        QCOMPARE(d.outcome, Outcome::Applied);
        QCOMPARE(valueOf(d, QStringLiteral("ARCHIVIST_PROFILE_DIR")), m_dir.filePath(QStringLiteral("exp")));
        QCOMPARE(valueOf(d, QStringLiteral("OPENAI_API_KEY")), QString());
        QCOMPARE(valueOf(d, QStringLiteral("GITHUB_TOKEN")), QString());
        QCOMPARE(valueOf(d, QStringLiteral("ARCHIVIST_RUNTIME_DIR")), QString());
        QCOMPARE(valueOf(d, QStringLiteral("PATH")), QStringLiteral("<unchanged>"));
        QCOMPARE(valueOf(d, QStringLiteral("ARCHIVIST_OBSERVATORY_DIR")), QDir(m_dir.filePath(QStringLiteral("exp"))).filePath(QStringLiteral("observatory")));
        // Names only are reported, never values.
        QVERIFY(!QJsonDocument(d.toJson()).toJson().contains("sk-synthetic"));

        // A database path outside the profile is refused outright.
        QProcessEnvironment db;
        db.insert(QStringLiteral("ARCHIVIST_DB_PATH"), m_dir.filePath(QStringLiteral("system/archivist.db")));
        QCOMPARE(decide(inputs(identity(QStringLiteral("preview"), directory(QStringLiteral("pre"))), db)).outcome, Outcome::Refused);
    }

    void stableKeepsItsCredentials()
    {
        QProcessEnvironment env;
        env.insert(QStringLiteral("OPENAI_API_KEY"), QStringLiteral("sk-synthetic"));
        const Decision d = decide(inputs(identity(QStringLiteral("stable"), {{QStringLiteral("mode"), QStringLiteral("system")}}), env));
        QCOMPARE(valueOf(d, QStringLiteral("OPENAI_API_KEY")), QStringLiteral("<unchanged>"));
    }

    void aTestProfileAlwaysWins()
    {
        QProcessEnvironment env;
        env.insert(QStringLiteral("ARCHIVIST_PROFILE_DIR"), m_dir.filePath(QStringLiteral("trial")));
        const Decision d = decide(inputs(identity(QStringLiteral("stable"), {{QStringLiteral("mode"), QStringLiteral("system")}}), env));
        QCOMPARE(d.outcome, Outcome::Applied);
        QCOMPARE(d.profileMode, QStringLiteral("test-profile"));
        QCOMPARE(d.profileDirectory, m_dir.filePath(QStringLiteral("trial")));
    }

    void maintenanceMarkerRefusesAllButForgesOwnRun()
    {
        const QByteArray id = identity(QStringLiteral("experimental"), directory(QStringLiteral("busy")));
        writeMarker(QStringLiteral("busy"), 4242, QStringLiteral("op-1"));
        QCOMPARE(decide(inputs(id)).outcome, Outcome::Refused);
        QProcessEnvironment other;
        other.insert(QString::fromLatin1(maintenanceVariable), QStringLiteral("op-2"));
        QCOMPARE(decide(inputs(id, other)).outcome, Outcome::Refused);
        QProcessEnvironment ours;
        ours.insert(QString::fromLatin1(maintenanceVariable), QStringLiteral("op-1"));
        QCOMPARE(decide(inputs(id, ours)).outcome, Outcome::Applied);
        // A marker left by a Forge that has exited doesn't lock the profile.
        writeMarker(QStringLiteral("busy"), 999999, QStringLiteral("op-1"));
        QCOMPARE(decide(inputs(id)).outcome, Outcome::Applied);
        // A journaled change (pid 0) holds the profile until Forge finishes
        // or recovers it, and says where to recover it.
        writeMarker(QStringLiteral("busy"), 0, QStringLiteral("op-1"));
        const Decision journaled = decide(inputs(id));
        QCOMPARE(journaled.outcome, Outcome::Refused);
        QVERIFY2(journaled.message.contains(QStringLiteral("Recover Stable")), qPrintable(journaled.message));
    }

    void identitySitsBesideTheInstallPrefix()
    {
        const QString root = m_dir.filePath(QStringLiteral("installs/exp-x-0001"));
#if defined(Q_OS_MACOS)
        const QString exeDir = root + QStringLiteral("/app/archivist-qt.app/Contents/MacOS");
#elif defined(Q_OS_WIN)
        const QString exeDir = root + QStringLiteral("/app");
#else
        const QString exeDir = root + QStringLiteral("/app/bin");
#endif
        QVERIFY(QDir().mkpath(exeDir));
        QCOMPARE(QDir::fromNativeSeparators(identityPathFor(exeDir)), QDir::cleanPath(root + QStringLiteral("/archivist-installation.json")));
    }
};

QTEST_GUILESS_MAIN(InstallationIdentityTest)
#include "core_installation_identity_test.moc"
