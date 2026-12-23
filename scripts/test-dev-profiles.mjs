// Disposable developer profiles with synthetic users (scripts/dev-profiles.mjs).
// The app side, the simulated sign-in that reads dev-identity.json, is tested
// in frontend/tests/account_store_test.cpp.
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import {
  IDENTITY_FILE,
  MARKER,
  createProfile,
  defaultRoot,
  deleteProfile,
  listProfiles,
  profileEnvironment,
  repositoryRoot,
  resetProfile,
  seedProfile,
  setAuth,
  syntheticUser,
  validName,
} from "./dev-profiles.mjs";

function tempRoot() {
  return fs.mkdtempSync(path.join(os.tmpdir(), "archivist-dev-profiles-"));
}

const readJson = (file) => JSON.parse(fs.readFileSync(file, "utf8"));

test("profiles live in this checkout's ignored runtime folder", () => {
  assert.equal(defaultRoot, path.join(repositoryRoot, "runtime", "dev-profiles"));
  assert.match(fs.readFileSync(path.join(repositoryRoot, ".gitignore"), "utf8"), /^\/runtime\/$/m);
});

test("names can't leave the profiles folder", () => {
  assert.equal(validName("alice"), true);
  for (const name of ["", "..", "../x", "a/b", "Alice", "a b", "-a"]) {
    assert.equal(validName(name), false, name);
  }
  assert.throws(() => createProfile("../escape", { root: tempRoot() }), /not a valid profile name/);
});

test("synthetic users can't be real people", () => {
  const user = syntheticUser("alice");
  assert.equal(user.accountId, "dev-alice");
  assert.match(user.email, /@example\.test$/);
  assert.match(user.name, /synthetic/);
  assert.notEqual(syntheticUser("bob", 1).subject.split("|")[0], user.subject.split("|")[0]);
});

test("create writes a marked profile that signs in as the first user", () => {
  const root = tempRoot();
  const directory = createProfile("team", { root, users: ["alice", "bob"] });
  assert.ok(fs.existsSync(path.join(directory, MARKER)));
  const identity = readJson(path.join(directory, IDENTITY_FILE));
  assert.deepEqual(identity.users.map((user) => user.key), ["alice", "bob"]);
  assert.equal(identity.signInAs, "alice");
  assert.equal(identity.state, "signed-in");
  assert.throws(() => createProfile("team", { root }), /already exists/);
});

test("auth switches the simulated user and state", () => {
  const root = tempRoot();
  createProfile("team", { root, users: ["alice", "bob"] });
  setAuth("team", "expired", { root, as: "bob" });
  const identity = readJson(path.join(root, "team", IDENTITY_FILE));
  assert.equal(identity.signInAs, "bob");
  assert.equal(identity.state, "expired");
  assert.throws(() => setAuth("team", "sideways", { root }), /Unknown state/);
  assert.throws(() => setAuth("team", "signed-in", { root, as: "mallory" }), /No synthetic user/);
  assert.throws(() => setAuth("nobody", "signed-in", { root }), /No developer profile/);
});

test("seed gives each synthetic user an associated local profile", () => {
  const root = tempRoot();
  const { directory, profiles } = seedProfile("team", { root });
  assert.deepEqual(profiles.map((profile) => profile.id), ["default", "dev-alice", "dev-bob", "dev-carol"]);
  const registry = readJson(path.join(directory, "profiles.json"));
  assert.equal(registry.activeProfileId, "default");
  assert.equal(registry.profiles[0].account, undefined);
  assert.deepEqual(registry.profiles[1].account, { environment: "simulated", id: "dev-alice" });
  assert.ok(fs.statSync(path.join(directory, "profiles", "dev-bob")).isDirectory());
  assert.throws(() => seedProfile("team", { root }), /Reset it first/);
  assert.equal(listProfiles({ root })[0].localProfiles, 4);
});

test("reset and delete only ever remove marked profiles", () => {
  const root = tempRoot();
  const directory = createProfile("team", { root, users: ["alice", "bob"] });
  fs.writeFileSync(path.join(directory, "archivist.db"), "data");
  setAuth("team", "offline", { root, as: "bob" });
  resetProfile("team", { root });
  assert.equal(fs.existsSync(path.join(directory, "archivist.db")), false);
  const identity = readJson(path.join(directory, IDENTITY_FILE));
  assert.deepEqual(identity.users.map((user) => user.key), ["alice", "bob"]);
  assert.equal(identity.state, "signed-in");

  // A folder without the marker is never deleted.
  fs.mkdirSync(path.join(root, "precious"));
  fs.writeFileSync(path.join(root, "precious", "keep.txt"), "mine");
  assert.throws(() => deleteProfile("precious", { root }), /No developer profile/);
  assert.ok(fs.existsSync(path.join(root, "precious", "keep.txt")));
  assert.deepEqual(listProfiles({ root }).map((profile) => profile.name), ["team"]);

  deleteProfile("team", { root });
  assert.equal(fs.existsSync(directory), false);
});

test("the app runs inside the profile, with its own database", () => {
  const env = profileEnvironment("/tmp/dev-profile", { ARCHIVIST_DB_PATH: "/home/me/archivist.db", KEEP: "1" });
  assert.equal(env.ARCHIVIST_PROFILE_DIR, "/tmp/dev-profile");
  assert.equal(env.ARCHIVIST_DB_PATH, undefined);
  assert.equal(env.KEEP, "1");
});
