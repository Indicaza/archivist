// One place that decides how Archivist's native (CMake) builds are
// configured, so every entry point (qt-build, qt-test, package-mac,
// Observatory) configures the same way on macOS, Linux and Windows.
//
//   node scripts/native-config.mjs configure <debug|test|release|package|forge> [--if-needed] [--fresh]
//   node scripts/native-config.mjs build <debug|test|release|package|forge> [target ...]
//   node scripts/native-config.mjs cache-valid <source-dir> <build-dir> [Debug|Release]
//   node scripts/native-config.mjs describe <debug|test|release|package|forge>
//
// Each configuration has its own build directory under build/, outside the
// source tree. Inputs, all optional:
//   ARCHIVIST_QT_PREFIX       Qt kit folder, e.g. ~/Qt/6.8.3/macos (or --qt-prefix)
//   CMAKE_PREFIX_PATH         more search prefixes (path-list separated)
//   ARCHIVIST_NO_HOMEBREW=1   don't add `brew --prefix` on macOS
//   CMAKE_TOOLCHAIN_FILE      toolchain file (or ARCHIVIST_CMAKE_TOOLCHAIN_FILE)
//   CXX                       C++ compiler for a fresh configure
//   ARCHIVIST_CMAKE_GENERATOR generator (default Ninja); multi-config
//                             generators such as Visual Studio get --config
//   ARCHIVIST_COMPILER_LAUNCHER compiler cache: ccache, sccache, a path, or
//                             "none". Default on macOS and Linux: ccache,
//                             else sccache, when one is on PATH; on Windows
//                             only when named. Compiles are then shared
//                             across build directories and worktrees.
//
// A build directory whose cache came from a different source path,
// generator, build type, compiler or toolchain is stale: it is removed and
// configured fresh, with a message saying why. A change of search prefixes
// reconfigures in place.
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const scriptPath = fileURLToPath(import.meta.url);
const defaultRoot = path.resolve(path.dirname(scriptPath), "..");
const fingerprintName = ".archivist-configure.json";
const fingerprintVersion = 1;

export const presets = {
  debug: { directory: "frontend-debug", buildType: "Debug", definitions: {} },
  test: { directory: "frontend-test", buildType: "Debug", definitions: { ARCHIVIST_BUILD_TESTS: "ON" } },
  // Repository paths off: the shipped app must not read this checkout's
  // database, IDE build or node_modules.
  release: { directory: "frontend-release", buildType: "Release", definitions: { ARCHIVIST_USE_REPOSITORY_PATHS: "OFF" } },
  // What Archivist Forge packages (forge/FORGE.md#packaging): a release
  // build whose `cmake --install` is a self-contained installation, and
  // which refuses to start without a Forge installation identity.
  package: {
    directory: "frontend-package",
    buildType: "Release",
    definitions: { ARCHIVIST_USE_REPOSITORY_PATHS: "OFF", ARCHIVIST_INSTALLATION_GUARD: "ON", ARCHIVIST_DEPLOY_RUNTIME: "ON" },
  },
  // Archivist Forge itself (forge/CMakeLists.txt), built from this checkout.
  forge: { directory: "forge-release", buildType: "Release", source: "forge", definitions: { FORGE_BUILD_TESTS: "ON" } },
};

const isMultiConfig = (generator) => /Visual Studio|Xcode|Multi-Config/i.test(generator);

function which(command) {
  const result = spawnSync(process.platform === "win32" ? "where" : "which", [command], { encoding: "utf8" });
  const first = result.status === 0 ? result.stdout.split(/\r?\n/).find(Boolean) : "";
  return first ? path.resolve(first.trim()) : "";
}

function realPath(file) {
  if (!file) {
    return "";
  }
  const resolved = path.isAbsolute(file) ? file : which(file);
  try {
    return fs.realpathSync(resolved);
  } catch {
    return resolved;
  }
}

function homebrewPrefix(env) {
  if (process.platform !== "darwin" || env.ARCHIVIST_NO_HOMEBREW === "1") {
    return "";
  }
  const result = spawnSync("brew", ["--prefix"], { encoding: "utf8" });
  return result.status === 0 ? result.stdout.trim() : "";
}

// Everything a configure depends on, from the environment and options.
export function resolveConfiguration(presetName, { root = defaultRoot, source, qtPrefix, env = process.env } = {}) {
  const preset = presets[presetName];
  if (!preset) {
    throw new Error(`Unknown configuration "${presetName}". Use one of: ${Object.keys(presets).join(", ")}.`);
  }

  const prefixes = [];
  const explicitQt = qtPrefix ?? env.ARCHIVIST_QT_PREFIX ?? "";
  if (explicitQt) {
    prefixes.push(path.resolve(explicitQt));
  }
  for (const entry of (env.CMAKE_PREFIX_PATH ?? "").split(path.delimiter)) {
    if (entry) {
      prefixes.push(path.resolve(entry));
    }
  }
  const brew = homebrewPrefix(env);
  if (brew) {
    prefixes.push(brew);
  }

  const generator = env.ARCHIVIST_CMAKE_GENERATOR || "Ninja";
  const compiler = env.CXX ? realPath(env.CXX) : "";
  const sourceDirectory = path.resolve(source ?? path.join(root, preset.source ?? "frontend"));
  return {
    name: presetName,
    sourceDirectory,
    buildDirectory: path.join(root, "build", preset.directory),
    buildRoot: path.join(root, "build"),
    buildType: preset.buildType,
    generator,
    multiConfig: isMultiConfig(generator),
    prefixes: [...new Set(prefixes)],
    toolchain: env.ARCHIVIST_CMAKE_TOOLCHAIN_FILE || env.CMAKE_TOOLCHAIN_FILE || "",
    compiler,
    launcher: compilerLauncher(env, generator),
    definitions: preset.definitions,
  };
}

// The compiler cache to put in front of the compiler, or "". Only Ninja and
// Makefile generators honour CMAKE_CXX_COMPILER_LAUNCHER. On Windows it must
// be named: tool bundles there (Strawberry Perl, old MinGW kits) put stale
// ccache builds on PATH that break the build.
export function compilerLauncher(env = process.env, generator = "Ninja", find = which, platform = process.platform) {
  const requested = (env.ARCHIVIST_COMPILER_LAUNCHER ?? "").trim();
  if (/^(none|off|0)$/i.test(requested) || isMultiConfig(generator)) {
    return "";
  }
  if (requested) {
    return path.isAbsolute(requested) ? requested : find(requested) || "";
  }
  if (platform === "win32") {
    return "";
  }
  return find("ccache") || find("sccache") || "";
}

export function configureArguments(config) {
  const args = ["-S", config.sourceDirectory, "-B", config.buildDirectory, "-G", config.generator];
  if (config.multiConfig) {
    args.push(`-DCMAKE_CONFIGURATION_TYPES=${config.buildType}`);
  } else {
    args.push(`-DCMAKE_BUILD_TYPE=${config.buildType}`);
  }
  if (config.prefixes.length > 0) {
    args.push(`-DCMAKE_PREFIX_PATH=${config.prefixes.join(";")}`);
  }
  if (config.toolchain) {
    args.push(`-DCMAKE_TOOLCHAIN_FILE=${path.resolve(config.toolchain)}`);
  }
  if (config.compiler) {
    args.push(`-DCMAKE_CXX_COMPILER=${config.compiler}`);
  }
  // Always passed, so turning the cache off also clears it from the cache.
  args.push(`-DCMAKE_CXX_COMPILER_LAUNCHER=${config.launcher ?? ""}`);
  if (config.launcher) {
    args.push(`-DCMAKE_OBJCXX_COMPILER_LAUNCHER=${config.launcher}`);
    // MSVC's default /Zi writes a shared .pdb that no compiler cache can
    // reuse; embed debug info in each object (/Z7) instead.
    args.push("-DCMAKE_POLICY_DEFAULT_CMP0141=NEW", "-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>");
  }
  for (const [name, value] of Object.entries(config.definitions)) {
    args.push(`-D${name}=${value}`);
  }
  return args;
}

export function buildArguments(config, targets = []) {
  const args = ["--build", config.buildDirectory];
  if (config.multiConfig) {
    args.push("--config", config.buildType);
  }
  if (targets.length > 0) {
    args.push("--target", ...targets);
  }
  return args;
}

function readCache(buildDirectory) {
  let text;
  try {
    text = fs.readFileSync(path.join(buildDirectory, "CMakeCache.txt"), "utf8");
  } catch {
    return null;
  }
  const values = {};
  for (const line of text.split(/\r?\n/)) {
    const match = /^([A-Za-z0-9_]+):[A-Z]+=(.*)$/.exec(line);
    if (match) {
      values[match[1]] = match[2];
    }
  }
  return values;
}

function samePath(left, right) {
  if (!left || !right) {
    return left === right;
  }
  const normalize = (value) => {
    let resolved = path.resolve(value);
    try {
      resolved = fs.realpathSync(resolved);
    } catch {
      // Keep the unresolved path.
    }
    return process.platform === "win32" || process.platform === "darwin" ? resolved.toLowerCase() : resolved;
  };
  return normalize(left) === normalize(right);
}

// Returns { state: "valid" | "missing" | "stale" | "reconfigure", reason }.
// structuralOnly ignores the configure record (prefixes and options).
export function cacheState(config, { structuralOnly = false } = {}) {
  const cache = readCache(config.buildDirectory);
  if (!cache) {
    return { state: "missing", reason: "no CMake cache" };
  }
  if (!samePath(cache.CMAKE_HOME_DIRECTORY, config.sourceDirectory)) {
    return { state: "stale", reason: `cache was configured for ${cache.CMAKE_HOME_DIRECTORY}` };
  }
  if (cache.CMAKE_GENERATOR !== config.generator) {
    return { state: "stale", reason: `cache uses the ${cache.CMAKE_GENERATOR} generator, not ${config.generator}` };
  }
  if (!config.multiConfig && cache.CMAKE_BUILD_TYPE !== config.buildType) {
    return { state: "stale", reason: `cache is a ${cache.CMAKE_BUILD_TYPE || "default"} build, not ${config.buildType}` };
  }
  if (config.compiler && !samePath(cache.CMAKE_CXX_COMPILER, config.compiler)) {
    return { state: "stale", reason: `cache uses compiler ${cache.CMAKE_CXX_COMPILER}, not ${config.compiler}` };
  }
  // CMake stores C:/x/vcpkg.cmake; path.resolve gives C:\x\vcpkg.cmake.
  // Compare as paths, or every Windows build with a toolchain starts over.
  const cachedToolchain = cache.CMAKE_TOOLCHAIN_FILE ?? "";
  const wantedToolchain = config.toolchain ? path.resolve(config.toolchain) : "";
  if (cachedToolchain || wantedToolchain) {
    if (!cachedToolchain || !wantedToolchain || !samePath(cachedToolchain, wantedToolchain)) {
      return { state: "stale", reason: "toolchain file changed" };
    }
  }
  const graph = config.generator === "Ninja" || /Ninja/.test(config.generator) ? "build.ninja" : "";
  if (graph && !fs.existsSync(path.join(config.buildDirectory, graph))) {
    return { state: "reconfigure", reason: `${graph} is missing` };
  }

  if (structuralOnly) {
    return { state: "valid", reason: "" };
  }

  let fingerprint = null;
  try {
    fingerprint = JSON.parse(fs.readFileSync(path.join(config.buildDirectory, fingerprintName), "utf8"));
  } catch {
    // Configured before this script existed: reconfigure in place once.
  }
  if (fingerprint?.version !== fingerprintVersion) {
    return { state: "reconfigure", reason: "no configure record" };
  }
  if (JSON.stringify(fingerprint.prefixes) !== JSON.stringify(config.prefixes)
    || JSON.stringify(fingerprint.definitions) !== JSON.stringify(config.definitions)
    || (fingerprint.launcher ?? "") !== (config.launcher ?? "")) {
    return { state: "reconfigure", reason: "search prefixes, options or compiler cache changed" };
  }
  return { state: "valid", reason: "" };
}

function removeBuildDirectory(config) {
  // Only ever delete a directory under this checkout's build/ folder.
  const relative = path.relative(config.buildRoot, config.buildDirectory);
  if (!relative || relative.startsWith("..") || path.isAbsolute(relative)) {
    throw new Error(`Refusing to remove ${config.buildDirectory}: it is not under ${config.buildRoot}.`);
  }
  fs.rmSync(config.buildDirectory, { recursive: true, force: true });
}

// npm puts node_modules/.bin first on PATH for scripts. On Windows a
// package's `rc` shim there shadows the Windows resource compiler, and
// CMake's compiler check then fails. Native tools never need those shims.
export function toolEnvironment(env = process.env, platform = process.platform) {
  if (platform !== "win32") {
    return env;
  }
  const key = Object.keys(env).find((name) => name.toUpperCase() === "PATH") ?? "Path";
  const entries = String(env[key] ?? "").split(";");
  const kept = entries.filter((entry) => !/node_modules[\\/]\.bin[\\/]?$/i.test(entry.trim()));
  return { ...env, [key]: kept.join(";") };
}

// The environment for configure and build commands: toolEnvironment, plus
// CCACHE_BASEDIR so ccache hashes paths relative to the checkout and two
// worktrees (or build directories) of one commit share cache entries.
export function buildEnvironment(env = process.env, platform = process.platform) {
  const tools = toolEnvironment(env, platform);
  return tools.CCACHE_BASEDIR ? tools : { ...tools, CCACHE_BASEDIR: defaultRoot };
}

function cmake(args, options = {}) {
  const result = spawnSync("cmake", args, { stdio: "inherit", env: buildEnvironment(), ...options });
  if (result.error) {
    throw new Error(result.error.code === "ENOENT"
      ? "CMake was not found on PATH. Run npm run doctor for setup help."
      : result.error.message);
  }
  return result.status ?? 1;
}

export function configure(config, { ifNeeded = false, fresh = false, log = console.log } = {}) {
  const { state, reason } = fresh ? { state: "stale", reason: "--fresh" } : cacheState(config);

  if (ifNeeded && state === "valid") {
    log("CMake cache compatible; Ninja will check regeneration inputs.");
    return 0;
  }
  if (state === "stale") {
    log(`Resetting stale CMake cache in ${path.relative(path.dirname(config.buildRoot), config.buildDirectory)}: ${reason}.`);
    removeBuildDirectory(config);
  } else if (state === "reconfigure" && ifNeeded) {
    log(`Reconfiguring ${path.relative(path.dirname(config.buildRoot), config.buildDirectory)}: ${reason}.`);
  }

  const status = cmake(configureArguments(config));
  if (status !== 0) {
    log(`CMake configure failed. If the cache is broken, run: node scripts/native-config.mjs configure ${config.name} --fresh`);
    log("For missing dependencies, run: npm run doctor");
    return status;
  }

  fs.writeFileSync(
    path.join(config.buildDirectory, fingerprintName),
    `${JSON.stringify({
      version: fingerprintVersion,
      prefixes: config.prefixes,
      definitions: config.definitions,
      launcher: config.launcher ?? "",
    }, null, 2)}\n`,
  );
  return 0;
}

export function build(config, targets = []) {
  const status = configure(config, { ifNeeded: true });
  if (status !== 0) {
    return status;
  }
  return cmake(buildArguments(config, targets));
}

function parseCommandLine(argv) {
  const [command, ...rest] = argv;
  const flags = new Set();
  const positional = [];
  const values = {};
  for (let index = 0; index < rest.length; index += 1) {
    const argument = rest[index];
    if (["--qt-prefix", "--source", "--root"].includes(argument)) {
      if (rest[index + 1] === undefined) {
        throw new Error(`${argument} needs a value.`);
      }
      values[argument.slice(2)] = rest[index + 1];
      index += 1;
    } else if (argument.startsWith("--")) {
      flags.add(argument);
    } else {
      positional.push(argument);
    }
  }
  return {
    command,
    flags,
    positional,
    options: {
      qtPrefix: values["qt-prefix"],
      // Test hooks: configure a fixture project under a fixture root.
      source: values.source,
      root: values.root ? path.resolve(values.root) : defaultRoot,
    },
  };
}

function main(argv) {
  const { command, flags, positional, options } = parseCommandLine(argv);

  switch (command) {
    case "configure":
      return configure(resolveConfiguration(positional[0], options), {
        ifNeeded: flags.has("--if-needed"),
        fresh: flags.has("--fresh"),
      });
    case "build":
      return build(resolveConfiguration(positional[0], options), positional.slice(1));
    case "describe": {
      const config = resolveConfiguration(positional[0], options);
      console.log(JSON.stringify({
        ...config,
        configureArguments: configureArguments(config),
        buildArguments: buildArguments(config),
      }, null, 2));
      return 0;
    }
    case "cache-valid": {
      // Used by scripts/qt-build-cache-valid <source> <build>: is this a
      // reusable Debug Ninja cache for that source?
      const [source, buildDirectory, buildType = "Debug"] = positional;
      if (!source || !buildDirectory) {
        console.error("Usage: native-config.mjs cache-valid <source-dir> <build-dir> [Debug|Release]");
        return 2;
      }
      const resolved = path.resolve(buildDirectory);
      const config = {
        ...resolveConfiguration(buildType === "Release" ? "release" : "debug", { source }),
        buildDirectory: resolved,
        buildRoot: path.dirname(resolved),
      };
      return cacheState(config, { structuralOnly: true }).state === "valid" ? 0 : 1;
    }
    default:
      console.error("Usage: native-config.mjs <configure|build|describe|cache-valid> <debug|test|release|package|forge> [options]");
      return 2;
  }
}

// Run as a program, also through a symlinked path (Node resolves its own
// path, so compare real paths; macOS temp folders are symlinks).
if (process.argv[1] && fs.realpathSync(path.resolve(process.argv[1])) === fs.realpathSync(scriptPath)) {
  try {
    process.exitCode = main(process.argv.slice(2));
  } catch (error) {
    console.error(`native-config: ${error.message}`);
    process.exitCode = 1;
  }
}
