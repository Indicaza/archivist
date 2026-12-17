// Explains which Archivist prerequisites are present or missing on this
// machine and what to do about each. Read-only: it installs nothing and
// writes only to a temporary directory, which it removes.
//
//   npm run doctor                  full check, including the native probe
//   npm run doctor -- --no-native   skip the CMake probe (seconds faster)
//   npm run doctor -- --json        machine-readable report
//   npm run doctor -- --qt-prefix <dir>   Qt install to probe (also CMAKE_PREFIX_PATH)
//
// Exit status: 0 when every required item is present, 1 otherwise.
// See docs/platforms.md for the tested platforms.
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { resolveConfiguration } from "./native-config.mjs";

const scriptDirectory = path.dirname(fileURLToPath(import.meta.url));
const rootDirectory = path.resolve(scriptDirectory, "..");
const probeSource = path.join(scriptDirectory, "doctor", "probe");
const platform = process.platform;
const qtModules = ["Network", "Pdf", "Quick", "QuickControls2", "QuickDialogs2", "WebChannel", "WebEngineQuick", "Test"];

const hints = {
  node: {
    darwin: "Install Node 24 (nvm install, using the repository's .nvmrc), then nvm use.",
    linux: "Install Node 24 (nvm install, using the repository's .nvmrc), then nvm use.",
    win32: "Install Node 24 from nodejs.org or with nvm-windows (nvm install 24, nvm use 24).",
  },
  git: {
    darwin: "Install the Xcode Command Line Tools (xcode-select --install) or brew install git.",
    linux: "sudo apt install git",
    win32: "winget install Git.Git",
  },
  python: {
    darwin: "Install Python 3 (brew install python). The typography check uses it.",
    linux: "sudo apt install python3. The typography check uses it.",
    win32: "winget install Python.Python.3.12. The typography check uses it.",
  },
  cmake: {
    darwin: "brew install cmake",
    linux: "sudo apt install cmake (Ubuntu 24.04 ships 3.28)",
    win32: "winget install Kitware.CMake, or use the CMake bundled with Visual Studio",
  },
  ninja: {
    darwin: "brew install ninja",
    linux: "sudo apt install ninja-build",
    win32: "winget install Ninja-build.Ninja, or use the Ninja bundled with Visual Studio",
  },
  compiler: {
    darwin: "Install the Xcode Command Line Tools: xcode-select --install",
    linux: "sudo apt install build-essential (GCC 11+ or Clang 14+ for C++20)",
    win32: "Install Visual Studio 2022 with 'Desktop development with C++' and run from a Developer PowerShell",
  },
  sqlite: {
    darwin: "brew install sqlite (Homebrew's SQLite includes FTS5)",
    linux: "sudo apt install libsqlite3-dev (Ubuntu's SQLite includes FTS5)",
    win32: "Install SQLite with FTS5 (for example vcpkg install sqlite3[fts5]) and add it to CMAKE_PREFIX_PATH",
  },
  qt: {
    darwin: "brew install qt (6.8+). For a Qt Online Installer build, set CMAKE_PREFIX_PATH=<Qt>/6.x/macos",
    linux: "Install Qt 6.8+ with the Qt Online Installer (Ubuntu 24.04's packages are 6.4) and set CMAKE_PREFIX_PATH=<Qt>/6.x/gcc_64",
    win32: "Install Qt 6.8+ for MSVC 2022 x64 with the Qt Online Installer and set CMAKE_PREFIX_PATH=<Qt>\\6.x\\msvc2022_64",
  },
  qtModule: {
    darwin: "Homebrew's qt formula includes it; with the Qt installer, add the module (WebEngine and PDF are under Additional Libraries).",
    linux: "In the Qt Maintenance Tool, add the module (WebEngine and PDF are under Additional Libraries).",
    win32: "In the Qt Maintenance Tool, add the module (WebEngine and PDF are under Additional Libraries).",
  },
};

function hint(name) {
  return hints[name]?.[platform] ?? hints[name]?.linux ?? "";
}

function parseArguments(argv) {
  const options = { native: true, json: false, qtPrefix: "" };
  for (let index = 0; index < argv.length; index += 1) {
    const argument = argv[index];
    if (argument === "--no-native") {
      options.native = false;
    } else if (argument === "--json") {
      options.json = true;
    } else if (argument === "--qt-prefix" && argv[index + 1]) {
      options.qtPrefix = path.resolve(argv[index + 1]);
      index += 1;
    } else if (argument === "-h" || argument === "--help") {
      options.help = true;
    } else {
      throw new Error(`Unknown option: ${argument}`);
    }
  }
  return options;
}

function run(command, args, options = {}) {
  const result = spawnSync(command, args, {
    encoding: "utf8",
    shell: platform === "win32",
    timeout: 120_000,
    ...options,
  });
  return {
    ok: !result.error && result.status === 0,
    missing: result.error?.code === "ENOENT" || (platform === "win32" && result.status === 1 && /not recognized/i.test(result.stderr ?? "")),
    stdout: result.stdout ?? "",
    stderr: result.stderr ?? "",
  };
}

function versionOf(text) {
  return /(\d+)\.(\d+)(?:\.(\d+))?/.exec(text)?.slice(1, 4).map((part) => Number(part ?? 0)) ?? null;
}

function atLeast(version, minimum) {
  if (!version) {
    return false;
  }
  for (let index = 0; index < minimum.length; index += 1) {
    if ((version[index] ?? 0) !== minimum[index]) {
      return (version[index] ?? 0) > minimum[index];
    }
  }
  return true;
}

const checks = [];
function record(name, status, detail, fix = "") {
  checks.push({ name, status, detail, fix: status === "ok" ? "" : fix });
}

function checkTool(name, command, args, minimum, fixKey, { required = true } = {}) {
  const result = run(command, args);
  if (!result.ok) {
    record(name, required ? "missing" : "optional", `${command} was not found on PATH`, hint(fixKey));
    return null;
  }
  const version = versionOf(result.stdout + result.stderr);
  const shown = version ? version.join(".") : "unknown version";
  if (minimum && !atLeast(version, minimum)) {
    record(name, required ? "missing" : "optional", `${shown}, need ${minimum.join(".")}+`, hint(fixKey));
    return version;
  }
  record(name, "ok", shown);
  return version;
}

// The same search prefixes and toolchain the build uses
// (scripts/native-config.mjs): --qt-prefix or ARCHIVIST_QT_PREFIX,
// CMAKE_PREFIX_PATH, Homebrew unless ARCHIVIST_NO_HOMEBREW=1.
function probeConfiguration(options) {
  const config = resolveConfiguration("debug", { qtPrefix: options.qtPrefix || undefined });
  return { prefixes: config.prefixes, toolchain: config.toolchain };
}

function nativeProbe(options) {
  const buildDirectory = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-doctor-"));
  try {
    const { prefixes, toolchain } = probeConfiguration(options);
    const args = ["-S", probeSource, "-B", buildDirectory, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Debug"];
    if (prefixes.length > 0) {
      args.push(`-DCMAKE_PREFIX_PATH=${prefixes.join(";")}`);
    }
    if (toolchain) {
      args.push(`-DCMAKE_TOOLCHAIN_FILE=${toolchain}`);
    }
    const result = run("cmake", args, { cwd: buildDirectory });
    const values = {};
    for (const match of (result.stdout + result.stderr).matchAll(/ARCHIVIST_PROBE ([a-zA-Z0-9_]+)=(.*)/g)) {
      values[match[1]] = match[2].trim();
    }
    return { ok: result.ok, values, prefixes, output: result.stdout + result.stderr };
  } finally {
    fs.rmSync(buildDirectory, { recursive: true, force: true });
  }
}

const truthy = (value) => /^(1|on|yes|true|y)$/i.test(value ?? "");

function checkNative(options, haveCMake, haveNinja) {
  if (!options.native) {
    record("Native probe", "skipped", "--no-native");
    return {};
  }
  if (!haveCMake || !haveNinja) {
    record("Native probe", "skipped", "needs CMake and Ninja");
    return {};
  }

  const probe = nativeProbe(options);
  const v = probe.values;

  if (!v.compiler_id) {
    const firstError = probe.output.split("\n").find((line) => /error/i.test(line)) ?? "CMake could not configure a C++ project";
    record("C++ compiler", "missing", firstError.trim(), hint("compiler"));
    return { probe };
  }

  record("C++ compiler", "ok", `${v.compiler_id} ${v.compiler_version} (${v.system_processor}) at ${v.compiler_path}`);
  record(
    "C++20",
    truthy(v.cxx20) ? "ok" : "missing",
    truthy(v.cxx20) ? "concepts, span and string_view compile" : `${v.compiler_id} ${v.compiler_version} cannot compile C++20`,
    hint("compiler"),
  );

  if (!truthy(v.sqlite_found)) {
    record("SQLite", "missing", "find_package(SQLite3) found nothing", hint("sqlite"));
  } else {
    const runtime = v.sqlite_runtime_version || v.sqlite_version;
    const linked = `${runtime} at ${v.sqlite_library}`;
    if (!truthy(v.sqlite_fts5_compiles)) {
      record("SQLite", "missing", `${linked}: a test program could not link against it`, hint("sqlite"));
    } else if (v.sqlite_fts5_exit === "1") {
      record("SQLite FTS5", "missing", `${linked} was built without FTS5`, hint("sqlite"));
    } else if (v.sqlite_fts5_exit !== "0") {
      // It linked but did not run: usually a shared library the loader
      // cannot find (on Windows, sqlite3.dll not on PATH).
      record(
        "SQLite FTS5",
        "missing",
        `a test program linked against ${linked} but could not run (exit ${v.sqlite_fts5_exit || "unknown"}); the SQLite shared library is probably not on the loader path`,
        hint("sqlite"),
      );
    } else {
      record("SQLite FTS5", "ok", linked);
    }
  }

  const prefixNote = probe.prefixes.length > 0 ? `searched ${probe.prefixes.join(", ")}` : "no CMAKE_PREFIX_PATH or --qt-prefix given";
  if (!truthy(v.qt_found)) {
    record("Qt 6.8+", "missing", `Qt6 was not found (${prefixNote})`, hint("qt"));
  } else {
    const version = versionOf(v.qt_version);
    if (!atLeast(version, [6, 8])) {
      record("Qt 6.8+", "missing", `found Qt ${v.qt_version} at ${v.qt_dir}`, hint("qt"));
    } else {
      record("Qt 6.8+", "ok", `${v.qt_version} at ${v.qt_dir}`);
    }
    const missingModules = qtModules.filter((module) => !truthy(v[`qt_module_${module}`]));
    record(
      "Qt modules",
      missingModules.length === 0 ? "ok" : "missing",
      missingModules.length === 0 ? qtModules.join(", ") : `missing ${missingModules.join(", ")}`,
      hint("qtModule"),
    );
  }

  return { probe };
}

function main() {
  const options = parseArguments(process.argv.slice(2));
  if (options.help) {
    console.log(fs.readFileSync(fileURLToPath(import.meta.url), "utf8").split("\n").slice(0, 11).join("\n").replaceAll("// ", "").replaceAll("//", ""));
    return 0;
  }

  const nodeVersion = versionOf(process.versions.node);
  record(
    "Node 24",
    nodeVersion[0] === 24 ? "ok" : "missing",
    process.version,
    hint("node"),
  );
  checkTool("npm 10+", "npm", ["--version"], [10], "node");
  checkTool("Git", "git", ["--version"], null, "git");
  checkTool("Python 3", platform === "win32" ? "python" : "python3", ["--version"], [3, 8], "python");
  const cmake = checkTool("CMake 3.24+", "cmake", ["--version"], [3, 24], "cmake");
  const ninja = checkTool("Ninja", "ninja", ["--version"], null, "ninja");
  checkNative(options, cmake && atLeast(cmake, [3, 24]), Boolean(ninja));

  const failed = checks.filter((check) => check.status === "missing");
  const report = {
    platform: `${platform} ${os.release()} ${process.arch}`,
    root: rootDirectory,
    ok: failed.length === 0,
    checks,
  };

  if (options.json) {
    console.log(JSON.stringify(report, null, 2));
  } else {
    const marks = { ok: "ok  ", missing: "FAIL", optional: "warn", skipped: "skip" };
    console.log(`Archivist doctor · ${report.platform}`);
    for (const check of checks) {
      console.log(`  ${marks[check.status]}  ${check.name.padEnd(14)} ${check.detail}`);
      if (check.fix) {
        console.log(`        ${" ".repeat(14)} fix: ${check.fix}`);
      }
    }
    console.log(
      failed.length === 0
        ? "\nEverything Archivist needs to build and test is present."
        : `\n${failed.length} required item${failed.length === 1 ? " is" : "s are"} missing: ${failed.map((check) => check.name).join(", ")}.`,
    );
  }

  return failed.length === 0 ? 0 : 1;
}

try {
  process.exitCode = main();
} catch (error) {
  console.error(`doctor: ${error.message}`);
  process.exitCode = 2;
}
