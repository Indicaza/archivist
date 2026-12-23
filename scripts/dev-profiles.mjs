// Disposable developer profiles with synthetic users (see
// frontend/src/Core/Domains/Identity/IDENTITY.md). Each one is a folder the
// app runs in through ARCHIVIST_PROFILE_DIR, so nothing touches your own
// profile, Keychain or Auth0. Inside it, dev-identity.json makes a
// development build sign in with synthetic users instead of Auth0; release
// builds don't contain that code.
//
//   npm run dev:profile -- list
//   npm run dev:profile -- create <name> [--users alice,bob]
//   npm run dev:profile -- seed <name>         one local profile per synthetic user
//   npm run dev:profile -- auth <name> <state> [--as <user>]
//                                               state: signed-in | expired | denied | offline
//   npm run dev:profile -- reset <name>         delete everything in it and start fresh
//   npm run dev:profile -- delete <name>
//   npm run dev:profile -- path <name>
//   npm run dev:profile -- run <name> [-- <app arguments>]
//
// Switch between disposable profiles by running another one; switch between
// the local profiles inside one in Settings > Account. Profiles live in
// runtime/dev-profiles/ in this checkout (ignored by Git).
import { spawn } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const scriptPath = fileURLToPath(import.meta.url);
export const repositoryRoot = path.resolve(path.dirname(scriptPath), "..");
export const defaultRoot = path.join(repositoryRoot, "runtime", "dev-profiles");
// Only folders carrying this marker are ever deleted.
export const MARKER = ".archivist-dev-profile";
export const IDENTITY_FILE = "dev-identity.json";
export const STATES = ["signed-in", "expired", "denied", "offline"];
const DEFAULT_USERS = ["alice", "bob", "carol"];
const NAME = /^[a-z0-9][a-z0-9-]{0,40}$/;
// Synthetic sign-in methods, so linking can be tried from each.
const CONNECTIONS = ["google-oauth2", "github", "auth0"];

export function validName(name) {
  return typeof name === "string" && NAME.test(name);
}

function requireName(name, what = "profile") {
  if (!validName(name)) {
    throw new Error(`"${name ?? ""}" is not a valid ${what} name: use lowercase letters, digits and dashes.`);
  }
  return name;
}

export function profileDirectory(name, root = defaultRoot) {
  return path.join(root, requireName(name));
}

export function syntheticUser(key, index = 0) {
  requireName(key, "user");
  const connection = CONNECTIONS[index % CONNECTIONS.length];
  return {
    key,
    accountId: `dev-${key}`,
    subject: `${connection}|dev-${key}`,
    // example.test is reserved: it can never be a real person's address.
    email: `${key}@example.test`,
    name: `${key[0].toUpperCase()}${key.slice(1)} (synthetic)`,
  };
}

function readJson(file) {
  return JSON.parse(fs.readFileSync(file, "utf8"));
}

function writeJson(file, value) {
  fs.writeFileSync(file, `${JSON.stringify(value, null, 2)}\n`);
}

function existingProfile(name, root) {
  const directory = profileDirectory(name, root);
  if (!fs.existsSync(path.join(directory, MARKER))) {
    throw new Error(`No developer profile "${name}" in ${root}. Create it with: npm run dev:profile -- create ${name}`);
  }
  return directory;
}

export function createProfile(name, { root = defaultRoot, users = DEFAULT_USERS } = {}) {
  const directory = profileDirectory(name, root);
  if (fs.existsSync(directory)) {
    throw new Error(`${directory} already exists. Use reset to start it over.`);
  }
  if (!users.length) throw new Error("A developer profile needs at least one synthetic user.");
  fs.mkdirSync(directory, { recursive: true });
  fs.writeFileSync(path.join(directory, MARKER), "Disposable Archivist developer profile. Safe to delete.\n");
  writeJson(path.join(directory, IDENTITY_FILE), {
    users: users.map((key, index) => syntheticUser(key, index)),
    signInAs: users[0],
    state: "signed-in",
  });
  return directory;
}

export function setAuth(name, state, { root = defaultRoot, as } = {}) {
  if (!STATES.includes(state)) {
    throw new Error(`Unknown state "${state}". Use one of: ${STATES.join(", ")}.`);
  }
  const file = path.join(existingProfile(name, root), IDENTITY_FILE);
  const identity = readJson(file);
  if (as !== undefined) {
    if (!identity.users.some((user) => user.key === as)) {
      throw new Error(`No synthetic user "${as}" in ${name}. Users: ${identity.users.map((user) => user.key).join(", ")}.`);
    }
    identity.signInAs = as;
  }
  identity.state = state;
  writeJson(file, identity);
  return identity;
}

// One local profile per synthetic user, already associated with that user's
// account, beside the default profile (left local-only). The same registry
// the app writes: profiles.json and profiles/<id>/.
export function seedProfile(name, { root = defaultRoot } = {}) {
  const directory = fs.existsSync(path.join(profileDirectory(name, root), MARKER)) ? profileDirectory(name, root) : createProfile(name, { root });
  const registryFile = path.join(directory, "profiles.json");
  if (fs.existsSync(registryFile)) {
    throw new Error(`${name} already has local profiles. Reset it first to seed again.`);
  }
  const identity = readJson(path.join(directory, IDENTITY_FILE));
  const now = new Date().toISOString();
  const profiles = [{ id: "default", name: "Local profile", createdAt: now }];
  for (const user of identity.users) {
    const id = `dev-${user.key}`;
    fs.mkdirSync(path.join(directory, "profiles", id), { recursive: true });
    profiles.push({ id, name: user.name, createdAt: now, account: { environment: "simulated", id: user.accountId } });
  }
  writeJson(registryFile, { version: 1, activeProfileId: "default", profiles });
  return { directory, profiles };
}

export function deleteProfile(name, { root = defaultRoot } = {}) {
  const directory = existingProfile(name, root);
  const resolvedRoot = path.resolve(root);
  if (path.dirname(path.resolve(directory)) !== resolvedRoot) {
    throw new Error(`Refusing to delete ${directory}: it is not directly inside ${resolvedRoot}.`);
  }
  fs.rmSync(directory, { recursive: true, force: true });
}

export function resetProfile(name, { root = defaultRoot } = {}) {
  const identity = readJson(path.join(existingProfile(name, root), IDENTITY_FILE));
  deleteProfile(name, { root });
  return createProfile(name, { root, users: identity.users.map((user) => user.key) });
}

export function listProfiles({ root = defaultRoot } = {}) {
  if (!fs.existsSync(root)) return [];
  return fs
    .readdirSync(root)
    .filter((name) => validName(name) && fs.existsSync(path.join(root, name, MARKER)))
    .sort()
    .map((name) => {
      const directory = path.join(root, name);
      let identity = {};
      try {
        identity = readJson(path.join(directory, IDENTITY_FILE));
      } catch {
        // A profile without the file just has no simulated sign-in.
      }
      let localProfiles = 1;
      try {
        localProfiles = readJson(path.join(directory, "profiles.json")).profiles.length;
      } catch {
        // No registry yet: the default profile only.
      }
      return { name, directory, signInAs: identity.signInAs ?? "", state: identity.state ?? "", users: (identity.users ?? []).map((user) => user.key), localProfiles };
    });
}

// The environment for running the app in a developer profile.
export function profileEnvironment(directory, env = process.env) {
  const result = { ...env, ARCHIVIST_PROFILE_DIR: directory };
  // The database belongs in the profile, never one named elsewhere.
  delete result.ARCHIVIST_DB_PATH;
  return result;
}

function option(args, name) {
  const index = args.indexOf(name);
  return index >= 0 ? args[index + 1] : undefined;
}

function main(argv) {
  const separator = argv.indexOf("--");
  const own = separator >= 0 ? argv.slice(0, separator) : argv;
  const appArgs = separator >= 0 ? argv.slice(separator + 1) : [];
  const [command = "list", name, ...rest] = own;
  switch (command) {
    case "list": {
      const profiles = listProfiles();
      if (!profiles.length) {
        console.log(`No developer profiles yet. Create one with: npm run dev:profile -- create alice`);
        return 0;
      }
      for (const profile of profiles) {
        console.log(`${profile.name}  signs in as ${profile.signInAs || "-"} (${profile.state || "-"}), users ${profile.users.join(", ")}, ${profile.localProfiles} local profile(s)`);
      }
      return 0;
    }
    case "create": {
      const users = option(rest, "--users")?.split(",").map((user) => user.trim()).filter(Boolean);
      const directory = createProfile(name, { users: users?.length ? users : DEFAULT_USERS });
      console.log(`Created ${directory}\nRun it with: npm run dev:profile -- run ${name}`);
      return 0;
    }
    case "seed": {
      const { directory, profiles } = seedProfile(name);
      console.log(`Seeded ${directory} with ${profiles.length} local profiles: ${profiles.map((profile) => profile.id).join(", ")}`);
      return 0;
    }
    case "auth": {
      const identity = setAuth(name, rest[0], { as: option(rest, "--as") });
      console.log(`${name}: sign-ins return ${identity.signInAs}, state ${identity.state}`);
      return 0;
    }
    case "reset":
      console.log(`Reset ${resetProfile(name)}`);
      return 0;
    case "delete":
      deleteProfile(name);
      console.log(`Deleted developer profile ${name}`);
      return 0;
    case "path":
      console.log(existingProfile(name, defaultRoot));
      return 0;
    case "run": {
      const directory = existingProfile(name, defaultRoot);
      const child = spawn(process.execPath, [path.join(repositoryRoot, "scripts", "app-launcher.mjs"), "dev", ...(appArgs.length ? ["--", ...appArgs] : [])], {
        cwd: repositoryRoot,
        env: profileEnvironment(directory),
        stdio: "inherit",
      });
      child.on("exit", (code) => process.exit(code ?? 1));
      return undefined;
    }
    default:
      console.error(`Unknown command "${command}". See the top of scripts/dev-profiles.mjs.`);
      return 1;
  }
}

if (process.argv[1] && fs.realpathSync(path.resolve(process.argv[1])) === fs.realpathSync(scriptPath)) {
  try {
    const code = main(process.argv.slice(2));
    if (code !== undefined) process.exitCode = code;
  } catch (error) {
    console.error(error.message);
    process.exitCode = 1;
  }
}
