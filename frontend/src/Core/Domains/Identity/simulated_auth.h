#pragma once

#include "Core/Domains/Identity/auth_backend.h"

// Development builds only (ARCHIVIST_DEV_TOOLS): sign-in without Auth0, for
// trying the account flows with synthetic users. It is used only inside a
// disposable profile (ARCHIVIST_PROFILE_DIR) that has a dev-identity.json,
// which scripts/dev-profiles.mjs writes:
//
//   {
//     "users": [{"key": "alice", "accountId": "dev-…", "subject": "google-oauth2|dev-alice",
//                "email": "alice@example.test", "name": "Alice Example"}],
//     "signInAs": "alice",
//     "state": "signed-in"
//   }
//
// state: "signed-in" (sign-ins and refreshes succeed), "expired" (refreshes
// say the session ended), "denied" (sign-ins are cancelled) or "offline"
// (nothing can be reached). The file is read on every call, so the script can
// change it while the app runs. Nothing here makes a network request.
class SimulatedAuth final : public AuthBackend
{
    Q_OBJECT

public:
    explicit SimulatedAuth(QString file, QObject *parent = nullptr);

    // <disposable profile>/dev-identity.json
    static QString defaultFile();
    // A disposable profile with that file.
    static bool enabled();

    [[nodiscard]] QString environment() const override { return QStringLiteral("simulated"); }
    [[nodiscard]] bool configured() const override { return true; }
    [[nodiscard]] bool simulated() const override { return true; }
    [[nodiscard]] QString connectionFor(const QString &provider) const override { return provider; }

    void signIn(const SignInOptions &options) override;
    void cancel() override;
    void refresh(const QString &refreshToken) override;
    void revoke(const QString &) override {}
    void link(const QString &primaryAccessToken, const QString &primarySubject, const QString &secondaryIdToken) override;

private:
    QString m_file;
    int m_generation = 0;
};
