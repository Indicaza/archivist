// Builds the web IDE shell (Monaco and xterm) into frontend/dist/ide, or
// reuses the existing build when nothing it depends on has changed.
//
//   node scripts/build-ide.mjs           reuse a valid cached build
//   node scripts/build-ide.mjs --force   always rebuild
//
// A cached build is reused only when both of these hold:
//   - The input hash matches: the IDE sources, frontend/package.json, the
//     root package.json and package-lock.json, this script and the Node
//     major version.
//   - Every file in the recorded output inventory (index.html, chunks,
//     workers, assets) still exists with the same size and SHA-256.
// The inventory is written only after a successful build, so an
// interrupted or failed build is never reused.
import { createHash } from "node:crypto";
import {
  readdir,
  readFile,
  rename,
  rm,
  stat,
  writeFile,
} from "node:fs/promises";
import path from "node:path";
import { spawn } from "node:child_process";
import { fileURLToPath } from "node:url";

const scriptPath = fileURLToPath(import.meta.url);
const manifestName = ".archivist-build-manifest.json";
const legacyStampName = ".archivist-build-hash";
const manifestVersion = 1;
const cachedMessage = "Archivist IDE shell is unchanged; using cached build.";

function parseArguments(argv) {
  const options = {
    force: false,
    root: path.resolve(path.dirname(scriptPath), ".."),
  };
  for (let index = 0; index < argv.length; index += 1) {
    const argument = argv[index];
    if (argument === "--force") {
      options.force = true;
    } else if (argument === "--root" && argv[index + 1]) {
      // Test hook: build a fixture checkout instead of this one.
      options.root = path.resolve(argv[index + 1]);
      index += 1;
    } else {
      throw new Error(`Unknown option: ${argument}`);
    }
  }
  return options;
}

function layout(root) {
  const distributionRoot = path.join(root, "frontend", "dist", "ide");
  return {
    root,
    distributionRoot,
    manifestPath: path.join(distributionRoot, manifestName),
    legacyStampPath: path.join(distributionRoot, legacyStampName),
    inputPaths: [
      path.join(root, "frontend", "qml", "App", "Workbench", "IdeHost", "Web"),
      path.join(root, "frontend", "package.json"),
      path.join(root, "package.json"),
      path.join(root, "package-lock.json"),
      path.join(root, "scripts", "build-ide.mjs"),
    ],
  };
}

async function exists(candidatePath) {
  try {
    await stat(candidatePath);
    return true;
  } catch {
    return false;
  }
}

async function collectFiles(candidatePath, files, skip = () => false) {
  const details = await stat(candidatePath);

  if (details.isFile()) {
    files.push(candidatePath);
    return;
  }

  const entries = await readdir(candidatePath, { withFileTypes: true });
  entries.sort((left, right) => left.name.localeCompare(right.name));

  for (const entry of entries) {
    if (skip(entry.name)) {
      continue;
    }
    await collectFiles(path.join(candidatePath, entry.name), files, skip);
  }
}

function toPosix(relativePath) {
  return relativePath.split(path.sep).join("/");
}

async function sha256File(file) {
  return createHash("sha256").update(await readFile(file)).digest("hex");
}

async function calculateInputHash(paths) {
  const files = [];
  for (const inputPath of paths.inputPaths) {
    if (!(await exists(inputPath))) {
      // A missing lockfile is itself a state worth hashing.
      files.push(inputPath);
      continue;
    }
    await collectFiles(
      inputPath,
      files,
      (name) => name === "node_modules" || name === "dist",
    );
  }

  files.sort();
  const hash = createHash("sha256");
  hash.update(`node-major:${process.versions.node.split(".")[0]}\0`);

  for (const file of files) {
    hash.update(toPosix(path.relative(paths.root, file)));
    hash.update("\0");
    hash.update(await exists(file) ? await readFile(file) : "<missing>");
    hash.update("\0");
  }

  return hash.digest("hex");
}

async function outputInventory(distributionRoot) {
  const files = [];
  await collectFiles(
    distributionRoot,
    files,
    (name) => name === manifestName || name === legacyStampName,
  );
  const inventory = {};
  for (const file of files.sort()) {
    inventory[toPosix(path.relative(distributionRoot, file))] = {
      size: (await stat(file)).size,
      sha256: await sha256File(file),
    };
  }
  return inventory;
}

// Returns "" when the cached build can be reused, otherwise the reason not to.
async function cacheProblem(paths, inputHash) {
  let manifest;
  try {
    manifest = JSON.parse(await readFile(paths.manifestPath, "utf8"));
  } catch {
    return "no build inventory";
  }

  if (manifest?.version !== manifestVersion || typeof manifest.files !== "object") {
    return "build inventory is from an older format";
  }
  if (manifest.inputHash !== inputHash) {
    return "IDE sources, package files or the lockfile changed";
  }
  if (!manifest.files["index.html"]) {
    return "build inventory has no index.html";
  }

  for (const [relativePath, expected] of Object.entries(manifest.files)) {
    const file = path.join(paths.distributionRoot, relativePath);
    let details;
    try {
      details = await stat(file);
    } catch {
      return `${relativePath} is missing`;
    }
    if (!details.isFile() || details.size !== expected.size) {
      return `${relativePath} changed`;
    }
    if (await sha256File(file) !== expected.sha256) {
      return `${relativePath} changed`;
    }
  }

  return "";
}

function buildCommand() {
  // Test hook: a JSON array [command, ...args] run instead of the Vite build.
  const override = process.env.ARCHIVIST_IDE_BUILD_COMMAND;
  if (override) {
    const [command, ...args] = JSON.parse(override);
    return { command, args };
  }
  return { command: "npm", args: ["run", "build:ide", "-w", "frontend"] };
}

function runIdeBuild(root) {
  const { command, args } = buildCommand();
  return new Promise((resolve, reject) => {
    const child = spawn(command, args, {
      cwd: root,
      stdio: "inherit",
      shell: process.platform === "win32",
    });

    child.on("error", reject);
    child.on("exit", (code, signal) => {
      if (code === 0) {
        resolve();
        return;
      }

      reject(
        new Error(
          signal
            ? `IDE build stopped by ${signal}.`
            : `IDE build exited with code ${code}.`,
        ),
      );
    });
  });
}

async function main() {
  const options = parseArguments(process.argv.slice(2));
  const paths = layout(options.root);
  const inputHash = await calculateInputHash(paths);

  if (!options.force) {
    const problem = await cacheProblem(paths, inputHash);
    if (!problem) {
      console.log(cachedMessage);
      return;
    }
    console.log(`Rebuilding the Archivist IDE shell: ${problem}.`);
  }

  // Invalidate first, so a failed or interrupted build is never reused.
  await rm(paths.manifestPath, { force: true });
  await rm(paths.legacyStampPath, { force: true });

  await runIdeBuild(paths.root);

  if (!(await exists(path.join(paths.distributionRoot, "index.html")))) {
    throw new Error(`The IDE build finished without ${path.join(paths.distributionRoot, "index.html")}.`);
  }

  const manifest = {
    version: manifestVersion,
    inputHash,
    files: await outputInventory(paths.distributionRoot),
  };
  const temporary = `${paths.manifestPath}.${process.pid}`;
  await writeFile(temporary, `${JSON.stringify(manifest, null, 2)}\n`, "utf8");
  await rename(temporary, paths.manifestPath);
}

main().catch((error) => {
  console.error(`build-ide: ${error.message}`);
  process.exitCode = 1;
});
