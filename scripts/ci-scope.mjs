// Decides which CI jobs a change needs, so routine pull requests get fast
// Ubuntu feedback and macOS/Windows run where they matter (docs/platforms.md#ci).
//
//   node scripts/ci-scope.mjs [--base <ref>] [--event <name>] [--labels a,b] [--github-output <file>]
//
// Prints a JSON decision and, with --github-output, appends `native=`,
// `cross_platform=` and `systems=` (a JSON list for job matrices) lines.
//
//   native          the Ubuntu native build, tests and smoke. False only when
//                   every changed file is documentation or a portable script
//                   test, so an unknown file always builds.
//   cross_platform  the macOS and Windows jobs. True for anything that is not
//                   a pull request (pushes to main, the nightly run, manual
//                   runs), for a pull request labelled `full-ci`, and for any
//                   change to platform code, build and CI files, migrations
//                   and the database, permissions, secrets, processes and
//                   paths. Everything else is verified on Ubuntu before merge
//                   and on all three systems after it.
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const scriptPath = fileURLToPath(import.meta.url);
const root = path.resolve(path.dirname(scriptPath), "..");

// Files that cannot change what the native build produces.
const portableOnly = [
  /\.md$/i,
  /^docs\//,
  /^LICENSE/,
  /^\.git(ignore|attributes)$/,
  /^language-test-lab\//,
  /^scripts\/observatory\/test\//,
  /^scripts\/test-(?!native-|smoke|app-launcher|ci-scope)[^/]+\.mjs$/,
];

// Paths whose behaviour differs by operating system, or that guard data,
// permissions or the build itself.
const platformPaths = [
  [/(^|[/_.-])(mac|macos|darwin|apple|win|win32|windows|linux|posix|unix)([/_.-]|$)/i, "platform-specific file"],
  [/\.(mm|plist|rc|manifest|entitlements)$/i, "platform-specific file"],
  [/^packaging\//, "packaging"],
  [/^\.github\//, "CI configuration"],
  [/(^|\/)CMakeLists\.txt$|\.cmake$/, "build configuration"],
  [/^(package(-lock)?\.json|\.nvmrc|\.npmrc)$|^frontend\/package\.json$/, "toolchain or dependencies"],
  [/^scripts\/(native-[^/]+|smoke|app-launcher|doctor|qml-types|runtime-paths|check|ci-scope|build-ide)\.mjs$/, "build or verification script"],
  [/^frontend\/src\/Core\/Database\//, "database or migrations"],
  [/(secret|keychain|credential|permission|security|sandbox|profile|process|terminal|pty|file_system|filesystem|file_identity|path|login_environment)/i, "secrets, permissions, processes or paths"],
];

// Source that branches on the operating system.
const platformCode = /\bQ_OS_[A-Z]+|\b_WIN32\b|\b_MSC_VER\b|\b__APPLE__\b|\b__linux__\b|\bprocess\.platform\b|\bos\.platform\(\)/;

export function classify({ event, labels = [], files, contents = () => "" }) {
  const reasons = [];
  if (event !== "pull_request") {
    reasons.push(`${event || "manual"} run`);
  }
  if (labels.includes("full-ci")) {
    reasons.push("full-ci label");
  }
  for (const file of files) {
    const match = platformPaths.find(([pattern]) => pattern.test(file));
    if (match) {
      reasons.push(`${file}: ${match[1]}`);
    } else if (/\.(c|cc|cpp|h|hpp|mm|mjs|js|qml)$/i.test(file) && platformCode.test(contents(file))) {
      reasons.push(`${file}: branches on the operating system`);
    }
  }
  const native = event !== "pull_request" || labels.includes("full-ci")
    || files.length === 0 || files.some((file) => !portableOnly.some((pattern) => pattern.test(file)));
  return { native, cross_platform: reasons.length > 0, reasons };
}

function git(args) {
  const result = spawnSync("git", args, { cwd: root, encoding: "utf8" });
  if (result.status !== 0) {
    throw new Error(`git ${args.join(" ")} failed: ${result.stderr.trim()}`);
  }
  return result.stdout;
}

function parseArguments(argv) {
  const options = { base: "", event: process.env.GITHUB_EVENT_NAME ?? "", labels: [], githubOutput: "" };
  for (let index = 0; index < argv.length; index += 1) {
    const value = argv[index + 1];
    switch (argv[index]) {
      case "--base": options.base = value; break;
      case "--event": options.event = value; break;
      case "--labels": options.labels = (value ?? "").split(",").map((label) => label.trim()).filter(Boolean); break;
      case "--github-output": options.githubOutput = value; break;
      default: throw new Error(`Unknown option: ${argv[index]}`);
    }
    index += 1;
  }
  return options;
}

function main() {
  const options = parseArguments(process.argv.slice(2));
  // A pull request's checkout is a merge commit whose first parent is the base.
  const base = options.base || "HEAD^1";
  const files = options.event === "pull_request"
    ? git(["diff", "--name-only", "--no-renames", base, "HEAD"]).split("\n").filter(Boolean)
    : [];
  const decision = classify({
    event: options.event,
    labels: options.labels,
    files,
    contents: (file) => {
      try {
        return fs.readFileSync(path.join(root, file), "utf8");
      } catch {
        return "";
      }
    },
  });
  console.log(JSON.stringify({ ...decision, files: files.length }, null, 2));
  if (options.githubOutput) {
    const systems = decision.cross_platform ? ["Ubuntu", "macOS", "Windows"] : ["Ubuntu"];
    fs.appendFileSync(options.githubOutput, `native=${decision.native}\ncross_platform=${decision.cross_platform}\nsystems=${JSON.stringify(systems)}\n`);
  }
  return 0;
}

if (process.argv[1] && fs.realpathSync(path.resolve(process.argv[1])) === fs.realpathSync(scriptPath)) {
  try {
    process.exitCode = main();
  } catch (error) {
    console.error(`ci-scope: ${error.message}`);
    process.exitCode = 1;
  }
}
