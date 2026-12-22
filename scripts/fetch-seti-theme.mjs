// Downloads the pinned Seti icon theme (scripts/icon-inputs.json) and checks
// its SHA-256 checksums, so `npm run icons:check` works on a machine without
// VS Code, such as CI.
//
//   node scripts/fetch-seti-theme.mjs [--dir <directory>]
//
// The default directory, build/icon-inputs/seti-<tag>, is where
// vendor-icons.mjs looks after ARCHIVIST_SETI_THEME_DIR. Files are written
// only after every checksum matches. Behind a proxy, run with
// NODE_USE_ENV_PROXY=1.
import crypto from "node:crypto";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const rootDirectory = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const pin = JSON.parse(
  fs.readFileSync(path.join(rootDirectory, "scripts/icon-inputs.json"), "utf8"),
).seti;

export const defaultSetiDirectory = path.join(rootDirectory, "build/icon-inputs", `seti-${pin.tag}`);

function sha256(buffer) {
  return crypto.createHash("sha256").update(buffer).digest("hex");
}

function parseArguments(argv) {
  const options = {
    directory: defaultSetiDirectory,
    // Test hook: serve the files from somewhere other than GitHub.
    baseUrl: process.env.ARCHIVIST_SETI_BASE_URL
      || `https://raw.githubusercontent.com/microsoft/vscode/${pin.commit}/${pin.path}`,
  };
  for (let index = 0; index < argv.length; index += 1) {
    if (argv[index] === "--dir" && argv[index + 1]) {
      options.directory = path.resolve(argv[index + 1]);
      index += 1;
    } else {
      throw new Error(`Usage: node scripts/fetch-seti-theme.mjs [--dir <directory>] (unknown: ${argv[index]})`);
    }
  }
  return options;
}

function alreadyPresent(directory) {
  return Object.entries(pin.files).every(([name, expected]) => {
    try {
      return sha256(fs.readFileSync(path.join(directory, name))) === expected;
    } catch {
      return false;
    }
  });
}

async function download(url) {
  let response;
  try {
    response = await fetch(url, { signal: AbortSignal.timeout(60_000) });
  } catch (error) {
    throw new Error(`Could not download ${url}: ${error.cause?.message ?? error.message}`);
  }
  if (!response.ok) {
    throw new Error(`Could not download ${url}: HTTP ${response.status}`);
  }
  return Buffer.from(await response.arrayBuffer());
}

async function main() {
  const options = parseArguments(process.argv.slice(2));

  if (alreadyPresent(options.directory)) {
    console.log(`Pinned Seti theme (VS Code ${pin.tag}) is already in ${options.directory}`);
    return;
  }

  const downloads = {};
  for (const [name, expected] of Object.entries(pin.files)) {
    const url = `${options.baseUrl}/${name}`;
    const content = await download(url);
    const actual = sha256(content);
    if (actual !== expected) {
      throw new Error(
        `${name} from ${url} has SHA-256 ${actual}, expected ${expected} `
          + `(scripts/icon-inputs.json). Nothing was written.`,
      );
    }
    downloads[name] = content;
  }

  fs.mkdirSync(options.directory, { recursive: true });
  for (const [name, content] of Object.entries(downloads)) {
    const target = path.join(options.directory, name);
    const temporary = `${target}.download-${process.pid}`;
    fs.writeFileSync(temporary, content);
    fs.renameSync(temporary, target);
  }
  console.log(`Fetched the pinned Seti theme (VS Code ${pin.tag}) into ${options.directory}`);
}

// Run as a program, also through a symlinked path (Node resolves its own
// path, so compare real paths; macOS temp folders are symlinks).
if (process.argv[1] && fs.realpathSync(path.resolve(process.argv[1])) === fs.realpathSync(fileURLToPath(import.meta.url))) {
  main().catch((error) => {
    console.error(`fetch-seti-theme: ${error.message}`);
    process.exitCode = 1;
  });
}
