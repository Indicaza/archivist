# Identity and local profiles

Archivist gives each person one persistent Archivist account, however they sign in, without a server of our own and without uploading their data. Signing in is optional: Archivist works fully on its own, and an account only joins a local profile when the person says so.

## The pieces

```text
Settings > Account            qml/App/Settings/Account/AccountPanel.qml
→ Account store               App/Domains/Account/account_store.*     flows and the person's choices
→ Identity domain (Core)      Core/Domains/Identity/
    local_profiles.*          which local profiles exist, which account each has, which is active
    auth_backend.h            the sign-in interface
    auth_client.*             Auth0: system browser, PKCE, loopback redirect
    simulated_auth.*          development builds only: synthetic users from a file
    oidc.*                    PKCE, the authorize URL, callback and ID token checks
    account_identity.*        who signed in: the Archivist account ID and display fields
    auth_config.*             which tenant and application (public values only)
→ Core/Support/app_profile.*  where the active profile's data lives
→ Core/Support/secret_store.* the OS credential store, one namespace per profile
```

### Accounts and profiles are separate

- An **account** is an identity: the stable Archivist account ID, a UUID the tenant mints once per Auth0 user (see the Action below). It is the same whether the person signs in with Google, GitHub or email once those are linked. Nothing in Archivist keys to a provider's user ID or to an email address.
- A **local profile** owns data: the database, settings, caches, unsaved-edit recovery, imported themes and saved secrets (AI keys, the session). AI memories, preferences and modes live in the profile's database and settings, so they belong to the profile, not the account.
- A **Hat** is one way the person of a profile works (see [Hats and user intelligence](../UserIntelligence/USER_INTELLIGENCE.md)). Hats live in the profile's database; switching Hats never restarts Archivist or changes which data is loaded.
- A profile has at most one account, and an account at most one profile (`LocalProfiles::associate`). Accounts from the development and production tenants never mix (`accountEnvironment`).

The registry is `profiles.json` under `AppProfile::profilesRoot()`: the platform's app-data folder, or the test profile when `ARCHIVIST_PROFILE_DIR` is set. Without it there is one profile, `default`.

### Nothing moves

The `default` profile is the data Archivist always had, in the locations it always used: the same database rule, the same settings, and secrets under the same names. Associating it with an account writes one line to `profiles.json`. Any other profile lives in `profiles/<id>/` beside the registry, and its secrets are filed as `profile/<id>/<name>` (`AppProfile::secretAccount`).

### Switching restarts

The active profile is chosen once, at startup, before settings, the database and the background services (chat runs, agent tasks, semantic indexing, the Living Wiki, the IDE host) open: they all take the profile's database path. Switching profiles or accounts writes the new active profile and restarts Archivist, so two profiles' data are never loaded in one process, and every background job belongs to exactly one profile.

Still shared across profiles, because they are developer diagnostics rather than personal data: the checkout's `runtime/` logs and the Observatory's recordings.

### The flows

| Situation | What happens |
| --- | --- |
| No account | "local". Everything works. |
| A new account signs in on a local-only profile | "choose": **Use this profile** (associate it; nothing moves) or **Start a new profile**. Nothing is saved until the person picks. |
| A new account signs in on a profile that has another account | Only **Start a new profile**. The session is revoked, never saved in the other person's profile. |
| The account already has another profile | "elsewhere": **Switch to** that profile (restart). The session stays out of this profile. |
| Restart while signed in | Signed in at once; the session is refreshed in the background. Offline, the person stays signed in. |
| The server ended the session | Signed out; the profile and its association stay. |
| Sign out | The refresh token is revoked and deleted. The profile, its data and its association stay. |

A profile that signs in for the first time after a switch signs in again in its own process; tokens never cross from one profile to another.

## Sign-in (Auth0)

Native-app OAuth 2.0 per RFC 8252: authorization code with PKCE (S256), in the person's own browser, with the redirect to `http://127.0.0.1:<port>/callback`. The listener binds to the loopback address only, accepts one answer, checks `state`, and closes. The ID token comes straight from the token endpoint over TLS, so the client checks issuer, audience, authorized party, expiry and nonce (OpenID Connect Core 3.1.3.7) rather than the signature.

- No client secret and no Management API credentials are in the app. Domain and client ID are public.
- The refresh token is the only long-lived secret of the account. It lives in SecretStore under the active profile (Keychain, Credential Manager or the Secret Service). Provider API keys don't: they are in the profile's encrypted [credential vault](../../Support/CREDENTIAL_VAULT.md). With no keyring on Linux it is kept for the session only, never written in plain text.
- Release builds use `ARCHIVIST_AUTH0_DOMAIN` / `ARCHIVIST_AUTH0_CLIENT_ID` (CMake cache values). Development builds use `ARCHIVIST_AUTH0_DEV_DOMAIN` / `ARCHIVIST_AUTH0_DEV_CLIENT_ID`, and the environment variables `ARCHIVIST_AUTH0_DOMAIN` / `ARCHIVIST_AUTH0_CLIENT_ID` override them at run time. Left empty, the app works locally and says sign-in isn't set up.

**Authentication is not authorization.** Signing in with GitHub proves who someone is. It asks GitHub for nothing beyond the profile and email, and it gives Archivist no access to repositories. Access to third-party APIs will be its own explicit connection (for example through Auth0 Token Vault), never a side effect of signing in.

### Linking sign-in methods

Linking uses Auth0's user-initiated account linking, with proof of both identities:

1. The person signs in again as themselves (`prompt=login`), with a Management API access token limited to `update:current_user_identities` for their own user. It must be the same Auth0 user and Archivist account as the profile's.
2. They sign in with the method to link (`prompt=login`, that connection). Its ID token is the second proof.
3. Archivist calls `POST /api/v2/users/{primary}/identities` with the first token as the bearer and the second as `link_with`. Auth0 checks both.

Archivist never links by matching email addresses, and the tenant must not either (no auto-link Actions or extensions). It refuses to link a sign-in that already has its own local profile, because the linked user's Archivist account ID is discarded and that profile would be stranded; move what's needed first.

## Auth0 tenant setup

Two tenants, one for development and one for production, set up the same way.

1. **Application**: Applications > Create Application > **Native**. Note the domain and client ID.
   - Allowed Callback URLs: `http://127.0.0.1:47821/callback, http://127.0.0.1:47822/callback, http://127.0.0.1:47823/callback` (Auth0 has no wildcard ports; the app tries them in order).
   - Advanced > Grant Types: **Authorization Code** and **Refresh Token** only. Turn off Implicit, Password and Device Code.
   - Credentials > Authentication Method: **None**.
   - Refresh Token Rotation: on, reuse interval 0. Pick an absolute and an inactivity lifetime (for example 90 and 30 days).
2. **Connections** for the application:
   - **Google** (`google-oauth2`) with your own Google OAuth client in production (Auth0's dev keys are for testing only).
   - **GitHub** (`github`) with your own GitHub OAuth App. Request no repository permissions: only the profile and email.
   - **Email**: the database connection `Username-Password-Authentication`, with email verification on. (A passwordless email connection works too; set `AuthConfig::emailConnection` to its name.)
3. **Action**: Actions > Library > Create Action > Login / Post Login, deploy it, and add it to the Login flow:

   ```js
   // Mints the stable Archivist account ID once per Auth0 user and returns it
   // in the ID token. Linking keeps the primary user's ID.
   const crypto = require("crypto");

   exports.onExecutePostLogin = async (event, api) => {
     let id = event.user.app_metadata && event.user.app_metadata.archivist_account_id;
     if (!id) {
       id = crypto.randomUUID();
       api.user.setAppMetadata("archivist_account_id", id);
     }
     api.idToken.setCustomClaim("https://archivist.local/account_id", id);
   };
   ```

   Without it, sign-in fails with a message that names this Action.
4. **Linking**: the Auth0 Management API's user-delegated access must allow the application (Applications > APIs > Auth0 Management API > Settings, Application Access Policy). The default for first-party applications is to allow it; if the tenant uses per-app authorization, grant the application `update:current_user_identities` under Application Access > User-Delegated Access. Don't install email-based auto-linking.
5. Give the domain and client ID to the build: commit them as the CMake defaults, or pass `-DARCHIVIST_AUTH0_DEV_DOMAIN=… -DARCHIVIST_AUTH0_DEV_CLIENT_ID=…` (development) and `-DARCHIVIST_AUTH0_DOMAIN=… -DARCHIVIST_AUTH0_CLIENT_ID=…` (release). For a quick try in a development build, export `ARCHIVIST_AUTH0_DOMAIN` and `ARCHIVIST_AUTH0_CLIENT_ID` before `npm run dev`.

### Limits

- Linking needs both sign-ins in one sitting on this computer; there is no server to hold a pending link. Unlinking, account deletion and export are not in the app yet; the Auth0 dashboard can do them.
- The session is checked at startup only. An ID token is never sent anywhere by Archivist; the access token is used once, for linking.

## Developer profiles and synthetic users

`npm run dev:profile` (scripts/dev-profiles.mjs) makes disposable profiles in `runtime/dev-profiles/`, each run through `ARCHIVIST_PROFILE_DIR`, so nothing touches your own profile, Keychain or Auth0:

```sh
npm run dev:profile -- create team            # synthetic users alice, bob and carol
npm run dev:profile -- seed team              # plus one local profile per user, associated
npm run dev:profile -- auth team expired --as bob
npm run dev:profile -- run team               # npm run dev inside it
npm run dev:profile -- reset team
```

In a development build (`ARCHIVIST_DEV_TOOLS`, on by default with repository paths, off in release packages) a disposable profile that has `dev-identity.json` signs in with `SimulatedAuth` instead of Auth0: no browser, no network. The file names the users, who signs in next, and a state (`signed-in`, `expired`, `denied`, `offline`); it is read on every call, so `auth` changes it while the app runs. Settings > Account says when sign-in is simulated. Release builds contain none of this code.

## Not built yet, and where it goes

- **More identity providers** (Discord and others): an Auth0 connection, plus a name in `connectionFor`. No change to accounts or profiles.
- **Third-party API access and Token Vault**: a separate "connections" domain with its own consent and tokens per profile. Never derived from the sign-in.
- **Public creator profiles, portfolios, plugin attribution, friends, followers, collaborators, organizations, teams, shared projects**: keyed by the Archivist account ID. They need a hosted service, which this design deliberately leaves out.
- **Cloud sync, subscriptions and entitlements**: per account, applied to the profile associated with it.
- **Deletion, export and privacy controls**: a local profile is a folder that can be deleted by hand today; account-side controls need the hosted service or the Auth0 dashboard.
