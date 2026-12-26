import { spawnSync } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import zlib from "node:zlib";

// Vendored icon assets.
//
//   node scripts/vendor-icons.mjs            verify (default, read-only)
//   node scripts/vendor-icons.mjs --check    verify (read-only)
//   node scripts/vendor-icons.mjs --write    regenerate and publish
//   --allow-unpinned-seti                    accept a Seti theme that differs from the pin
//
// Every run resolves and validates all inputs (Seti theme and font, icon
// sets, output paths), then generates the complete output into a temporary
// tree. The Seti files must match the checksums pinned in
// scripts/icon-inputs.json (npm run icons:fetch-seti downloads them).
// --check compares that tree with the tracked assets and never writes
// to the repository. --write replaces only the files this script owns, and
// only after generation succeeded; it refuses to overwrite files with
// uncommitted changes unless --force is given. Hand-drawn icons (see
// handDrawnUiIcons and Assets/ui/ink/) are never touched.

const require = createRequire(import.meta.url);
const scriptDirectory = path.dirname(fileURLToPath(import.meta.url));
const defaultRootDirectory = path.resolve(scriptDirectory, "..");
const iconsRelativeDirectory = "frontend/qml/App/Icons";
const assetsRelativeDirectory = "Assets";
const registryRelativePath = "GeneratedSetiRegistry.js";
const handDrawnOnlyTones = new Set(["ink"]);
// The Seti theme version that reproduces the committed assets.
const setiPin = JSON.parse(
  fs.readFileSync(path.join(scriptDirectory, "icon-inputs.json"), "utf8"),
).seti;
const fetchedSetiDirectory = path.join(
  defaultRootDirectory,
  "build/icon-inputs",
  `seti-${setiPin.tag}`,
);

class InputError extends Error {}

const tones = {
  muted: "#9a9387",
  normal: "#d8d2c7",
  accent: "#b7aad2",
  success: "#3fb950",
  warning: "#d29922",
  danger: "#f85149",
  info: "#79c0ff",
  purple: "#a371f7",
};

// Drawn by hand in Assets/ui/<tone>/ because no vendored match fits;
// vendoring leaves them alone.
const handDrawnUiIcons = new Set([
  "git-branch", "lock", "home", "send", "stop-square", "pin", "bell", "sliders",
  "grip", "eye", "eye-off", "history", "arrow-right", "grid", "agent",
  "span-full", "span-half",
  // The graph workspace's tools (Agent and Swarm Studio).
  "cursor", "connect", "trash", "origin", "magnet", "undo", "redo", "graph",
  "recenter", "code", "variants", "immersive", "workbench",
  // The Intelligence Lab.
  "flask",
]);
// Also hand-drawn only: the "ink" tone (dark, for light controls) of send
// and stop-square.

const uiIcons = {
  workspace: ["layout-dashboard", "dashboard", "grid-layout", "module-four"],
  archive: ["archive-box", "archive", "folder-lock", "box"],
  search: ["search", "search-circle", "magnifying-glass"],
  plugin: ["plugin", "puzzle-piece", "module-three", "module-puzzle-2"],
  tools: ["tools-wench", "tool-box", "wrench", "hammer-wrench", "screwdriver-wrench"],
  library: ["library", "books", "book-open", "archive-books"],
  collection: ["folder-library", "folder-bookmark", "collection", "layers"],
  chat: ["chat-bubble", "chat", "messages-bubble", "conversation"],
  agent: ["user-robot", "robot", "artificial-intelligence", "user-circle"],
  terminal: ["terminal", "command-line", "code-monitor", "programming-browser"],
  file: ["file", "common-file-text", "document", "page"],
  "file-text": ["common-file-text", "file-text", "document-text"],
  "file-markdown": ["common-file-text", "file-code", "document-text"],
  "file-image": ["image-file", "file-image", "image-picture"],
  "file-pdf": ["file-pdf", "common-file-pdf", "document"],
  "file-word": ["file-word", "common-file-text", "document-text"],
  "file-document": ["common-file-text", "file-text", "document-text"],
  "file-excel": ["file-table", "common-file-double", "spreadsheet"],
  "file-spreadsheet": ["file-table", "spreadsheet", "table"],
  "file-powerpoint": ["presentation-projector", "presentation", "file"],
  "file-presentation": ["presentation-projector", "presentation", "file"],
  "file-model-3d": ["design-tool-pen-station", "cube", "shape-cube"],
  "file-archive": ["archive-box", "zip-file", "box"],
  "file-audio": ["audio-file", "music-note", "headphones"],
  "file-video": ["video-file", "video", "button-play"],
  "file-svg": ["vector-path", "design-tool-pen-station", "image-file"],
  "file-build": ["hammer-wrench", "tools-wench", "settings-cog"],
  "file-readme": ["book-open", "common-file-text", "document-text"],
  "file-license": ["legal-document", "common-file-text", "document-text"],
  folder: ["folder", "folder-empty", "folder-1"],
  "folder-open": ["folder-open", "folder-open-1", "folder"],
  "chevron-left": ["arrow-left", "chevron-left", "navigation-left"],
  "chevron-right": ["arrow-right", "chevron-right", "navigation-right"],
  "chevron-up": ["arrow-up", "chevron-up", "navigation-up"],
  "chevron-down": ["arrow-down", "chevron-down", "navigation-down"],
  add: ["add", "plus", "add-circle"],
  close: ["close", "remove", "delete", "multiply"],
  more: ["navigation-menu-horizontal", "more-horizontal", "menu-dots"],
  edit: ["pencil", "edit", "pen-write"],
  copy: ["copy-paste", "copy", "common-file-double"],
  "external-link": ["open-in-new-window", "external-link", "share-up"],
  reveal: ["target-center", "focus-frame", "locate-target"],
  refresh: ["synchronize-arrows", "refresh", "rotate-back"],
  settings: ["settings-cog", "cog", "settings-slider"],
  attach: ["attachment", "paperclip", "link"],
  expand: ["expand", "maximize", "arrow-expand"],
  collapse: ["collapse", "minimize", "arrow-shrink"],
  "zoom-in": ["zoom-in", "search-add", "magnifying-glass-add"],
  "zoom-out": ["zoom-out", "search-remove", "magnifying-glass-remove"],
  fit: ["expand-window", "fit-to-screen", "frame"],
  grid: ["layout-grid", "grid", "module-four"],
  list: ["list", "navigation-menu", "menu"],
  save: ["floppy-disk", "save", "download-box"],
  play: ["button-play", "play", "media-play"],
  stop: ["button-stop", "stop", "media-stop"],
  pause: ["button-pause", "pause", "media-pause"],
  check: ["check", "check-circle", "validate"],
  warning: ["warning-triangle", "alert-triangle", "warning"],
  error: ["remove-circle", "alert-circle", "error"],
  info: ["information-circle", "info-circle", "information"],
  "git-branch": ["branch-line", "git-branch", "hierarchy"],
  lock: ["lock-1", "padlock", "lock"],
  home: ["house-1", "home", "house"],
  send: ["arrow-up", "send", "navigation-up"],
  "stop-square": ["stop", "button-stop", "square"],
  pin: ["pin", "push-pin", "pin-1"],
  bell: ["bell", "alarm-bell", "notification"],
  sliders: ["settings-slider", "sliders", "equalizer"],
  grip: ["drag-handle", "grip", "menu-dots-vertical"],
  eye: ["eye", "eye-optic", "view"],
  "eye-off": ["eye-off", "invisible", "eye-slash"],
  history: ["history", "time-clock-circle", "clock"],
  "arrow-right": ["arrow-right", "navigation-right", "line-arrow-right"],
  "span-full": ["layout-window", "window", "rectangle"],
  "span-half": ["layout-column", "columns", "split-vertical"],
  "arrow-left-right": ["arrow-left-right", "synchronize-arrows", "move-horizontal"],
  "actual-size": ["expand-6", "focus-frame", "frame"],
  "context-memory": ["brain", "memory-chip", "database"],
  // Hats: the person's ways of working, and a Hat's own picture.
  hat: ["tall-hat"],
  image: ["landscape-2", "image-location"],
};


const codiconUiIcons = {
  search: "search",
  library: "folder-library",
  collection: "files",
  terminal: "terminal",
  "chevron-left": "chevron-left",
  "chevron-right": "chevron-right",
  "chevron-up": "chevron-up",
  "chevron-down": "chevron-down",
  add: "add",
  close: "close",
  more: "ellipsis",
  edit: "edit",
  copy: "copy",
  refresh: "refresh",
};

const compactFileIconCandidates = {
  markdown: ["markdown", "markdownlint"],
  yaml: ["yaml", "yml"],
  toml: ["toml"],
  xml: ["xml"],
  html: ["html", "html5"],
  css: ["css", "css3"],
  scss: ["scss", "sass"],
  sass: ["sass"],
  less: ["less"],
  javascript: ["js", "javascript"],
  javascriptreact: ["jsx", "reactjs", "react"],
  typescript: ["typescript", "ts"],
  typescriptreact: ["tsx", "reactjs", "react"],
  python: ["python"],
  rust: ["rust"],
  go: ["go"],
  java: ["java"],
  kotlin: ["kotlin"],
  swift: ["swift"],
  php: ["php"],
  c: ["c"],
  cpp: ["cplusplus", "cpp"],
  csharp: ["csharp"],
  qml: ["qml", "qt"],
  shell: ["shell", "bash"],
  powershell: ["powershell"],
  sql: ["sql", "database"],
  cmake: ["cmake"],
  docker: ["docker"],
  nodejs: ["nodejs", "node"],
  npm: ["npm"],
  pnpm: ["pnpm"],
  yarn: ["yarn"],
  bun: ["bun"],
  react: ["reactjs", "react"],
  vue: ["vue", "vuejs"],
  nextjs: ["nextjs", "next"],
  nuxt: ["nuxt", "nuxtjs"],
  svelte: ["svelte"],
  angular: ["angular"],
  vite: ["vite"],
  webpack: ["webpack"],
  tailwind: ["tailwind", "tailwindcss"],
  graphql: ["graphql"],
  ruby: ["ruby"],
  rails: ["rails"],
  laravel: ["laravel"],
  django: ["django"],
  flask: ["flask"],
  fastapi: ["fastapi"],
  dotnet: ["dotnet"],
  dart: ["dart"],
  flutter: ["flutter"],
  objectivec: ["objectivec", "objective-c"],
  lua: ["lua"],
  r: ["r"],
  matlab: ["matlab"],
  julia: ["julia"],
  elixir: ["elixir"],
  erlang: ["erlang"],
  haskell: ["haskell"],
  clojure: ["clojure"],
  scala: ["scala"],
  solidity: ["solidity"],
  zig: ["zig"],
  git: ["git"],
  github: ["github"],
  gitlab: ["gitlab"],
  postgresql: ["postgresql", "postgres"],
  mysql: ["mysql"],
  mongodb: ["mongodb", "mongo"],
  sqlite: ["sqlite"],
  redis: ["redis"],
  firebase: ["firebase"],
  supabase: ["supabase"],
  aws: ["aws"],
  azure: ["azure"],
  googlecloud: ["googlecloud", "gcp"],
  kubernetes: ["kubernetes", "k8s"],
  unreal: ["unreal", "unrealengine"],
  godot: ["godot"],
  unity: ["unity"],
  blender: ["blender"],
  maya: ["maya"],
  linux: ["linux"],
  apple: ["apple"],
  windows: ["windows"],

};

const setiRepresentativeFiles = {
  default: "file",
  markdown: "README.md",
  json: "settings.json",
  yaml: "config.yaml",
  toml: "config.toml",
  xml: "document.xml",
  html: "index.html",
  css: "styles.css",
  scss: "styles.scss",
  sass: "styles.sass",
  less: "styles.less",
  javascript: "app.js",
  javascriptreact: "Component.jsx",
  typescript: "app.ts",
  typescriptreact: "Component.tsx",
  python: "app.py",
  rust: "app.rs",
  go: "app.go",
  java: "App.java",
  kotlin: "App.kt",
  swift: "App.swift",
  php: "index.php",
  c: "main.c",
  cpp: "main.cpp",
  csharp: "Program.cs",
  qml: "Main.qml",
  shell: "script.sh",
  powershell: "script.ps1",
  sql: "schema.sql",
  cmake: "CMakeLists.txt",
  docker: "Dockerfile",
  nodejs: "package.json",
  npm: "package.json",
  pnpm: "pnpm-lock.yaml",
  yarn: "yarn.lock",
  bun: "bun.lockb",
  react: "Component.jsx",
  vue: "App.vue",
  nextjs: "next.config.js",
  nuxt: "nuxt.config.ts",
  svelte: "App.svelte",
  angular: "angular.json",
  vite: "vite.config.ts",
  webpack: "webpack.config.js",
  tailwind: "tailwind.config.js",
  graphql: "schema.graphql",
  ruby: "app.rb",
  rails: "Gemfile",
  laravel: "artisan",
  django: "manage.py",
  flask: "app.py",
  fastapi: "app.py",
  dotnet: "Program.cs",
  dart: "app.dart",
  flutter: "pubspec.yaml",
  objectivec: "app.m",
  lua: "app.lua",
  r: "analysis.r",
  matlab: "script.m",
  julia: "app.jl",
  elixir: "app.ex",
  erlang: "app.erl",
  haskell: "app.hs",
  clojure: "app.clj",
  scala: "app.scala",
  solidity: "Contract.sol",
  zig: "app.zig",
  git: ".gitignore",
  github: ".github/workflows/ci.yml",
  gitlab: ".gitlab-ci.yml",
  postgresql: "schema.sql",
  mysql: "schema.sql",
  mongodb: "database.js",
  sqlite: "database.sqlite",
  redis: "redis.conf",
  firebase: "firebase.json",
  kubernetes: "deployment.yaml",
  godot: "project.godot",
  linux: "script.sh",
  apple: "App.swift",
  windows: "Program.cs",
};


const setiLanguageIds = {
  javascriptreact: "javascriptreact",
  typescriptreact: "typescriptreact",
  react: "javascriptreact",
  shell: "shellscript",
};

const setiPalette = {
  blue: "#519aba",
  grey: "#4d5a5e",
  "grey-light": "#6d8086",
  green: "#8dc149",
  orange: "#e37933",
  pink: "#f55385",
  purple: "#a074c4",
  red: "#cc3e44",
  white: "#d4d7d6",
  yellow: "#cbcb41",
  ignore: "#41535b",
};

const languageBrandColors = {

  markdown: "#f2f2f2",
  json: "#f2c94c",
  yaml: "#cb171e",
  toml: "#9c4221",
  xml: "#f16529",
  html: "#e34f26",
  css: "#1572b6",
  scss: "#cd6799",
  sass: "#cc6699",
  less: "#1d365d",
  javascript: "#f7df1e",
  javascriptreact: "#61dafb",
  typescript: "#3178c6",
  typescriptreact: "#61dafb",
  python: "#3776ab",
  rust: "#dea584",
  go: "#00add8",
  java: "#e76f00",
  kotlin: "#a97bff",
  swift: "#f05138",
  php: "#777bb4",
  c: "#a8b9cc",
  cpp: "#00599c",
  csharp: "#9b4f96",
  qml: "#41cd52",
  shell: "#89e051",
  powershell: "#5391fe",
  sql: "#336791",
  cmake: "#064f8c",
  docker: "#2496ed",
  nodejs: "#5fa04e",
  npm: "#cb3837",
  pnpm: "#f69220",
  yarn: "#2c8ebb",
  bun: "#fbf0df",
  react: "#61dafb",
  vue: "#42b883",
  nextjs: "#f2f2f2",
  nuxt: "#00dc82",
  svelte: "#ff3e00",
  angular: "#dd0031",
  vite: "#bd34fe",
  webpack: "#8dd6f9",
  tailwind: "#38bdf8",
  graphql: "#e10098",
  ruby: "#cc342d",
  rails: "#d30001",
  laravel: "#ff2d20",
  django: "#44b78b",
  flask: "#f2f2f2",
  fastapi: "#009688",
  dotnet: "#512bd4",
  dart: "#0175c2",
  flutter: "#54c5f8",
  objectivec: "#438eff",
  lua: "#7f7fff",
  r: "#276dc3",
  matlab: "#e16737",
  julia: "#9558b2",
  elixir: "#6e4a7e",
  erlang: "#a90533",
  haskell: "#5d4f85",
  clojure: "#63b132",
  scala: "#dc322f",
  solidity: "#9b9b9b",
  zig: "#f7a41d",
  git: "#f05032",
  github: "#f2f2f2",
  gitlab: "#fc6d26",
  postgresql: "#4169e1",
  mysql: "#4479a1",
  mongodb: "#47a248",
  sqlite: "#0f80cc",
  redis: "#dc382d",
  firebase: "#ffca28",
  supabase: "#3ecf8e",
  aws: "#ff9900",
  azure: "#0078d4",
  googlecloud: "#4285f4",
  kubernetes: "#326ce5",
  unreal: "#f2f2f2",
  godot: "#478cbf",
  unity: "#f2f2f2",
  blender: "#f5792a",
  maya: "#37a5cc",
  linux: "#fcc624",
  apple: "#f2f2f2",
  windows: "#0078d4",
};

const languageIcons = {
  default: ["file"],
  markdown: ["markdown"],
  json: ["json"],
  yaml: ["yaml"],
  toml: ["toml"],
  xml: ["xml"],
  html: ["html5"],
  css: ["css3"],
  scss: ["sass"],
  sass: ["sass"],
  less: ["less"],
  javascript: ["javascript"],
  javascriptreact: ["react", "javascript"],
  typescript: ["typescript"],
  typescriptreact: ["react", "typescript"],
  python: ["python"],
  rust: ["rust"],
  go: ["go"],
  java: ["java"],
  kotlin: ["kotlin"],
  swift: ["swift"],
  php: ["php"],
  c: ["c"],
  cpp: ["cplusplus"],
  csharp: ["csharp"],
  qml: ["qt"],
  shell: ["bash", "linux"],
  powershell: ["powershell"],
  sql: ["azuresqldatabase", "postgresql", "mysql"],
  cmake: ["cmake"],
  docker: ["docker"],
  nodejs: ["nodejs"],
  npm: ["npm"],
  pnpm: ["pnpm"],
  yarn: ["yarn"],
  bun: ["bun"],
  react: ["react"],
  vue: ["vuejs"],
  nextjs: ["nextjs"],
  nuxt: ["nuxtjs"],
  svelte: ["svelte"],
  angular: ["angularjs"],
  vite: ["vitejs"],
  webpack: ["webpack"],
  tailwind: ["tailwindcss"],
  graphql: ["graphql"],
  ruby: ["ruby"],
  rails: ["rails"],
  laravel: ["laravel"],
  django: ["django"],
  flask: ["flask"],
  fastapi: ["fastapi"],
  dotnet: ["dotnetcore"],
  dart: ["dart"],
  flutter: ["flutter"],
  objectivec: ["objectivec"],
  lua: ["lua"],
  perl: ["perl"],
  r: ["r"],
  matlab: ["matlab"],
  julia: ["julia"],
  elixir: ["elixir"],
  erlang: ["erlang"],
  haskell: ["haskell"],
  ocaml: ["ocaml"],
  clojure: ["clojure"],
  scala: ["scala"],
  groovy: ["groovy"],
  solidity: ["solidity"],
  zig: ["zig"],
  nim: ["nim"],
  crystal: ["crystal"],
  fortran: ["fortran"],
  git: ["git"],
  github: ["github"],
  gitlab: ["gitlab"],
  postgresql: ["postgresql"],
  mysql: ["mysql"],
  mongodb: ["mongodb"],
  sqlite: ["sqlite"],
  redis: ["redis"],
  firebase: ["firebase"],
  supabase: ["supabase"],
  aws: ["amazonwebservices"],
  azure: ["azure"],
  googlecloud: ["googlecloud"],
  kubernetes: ["kubernetes"],
  unreal: ["unrealengine"],
  godot: ["godot"],
  unity: ["unity"],
  blender: ["blender"],
  maya: ["maya"],
  linux: ["linux"],
  apple: ["apple"],
  windows: ["windows11", "windows8"],
};

function loadIconSet(packageName) {
  const filename = require.resolve(`${packageName}/icons.json`);
  return JSON.parse(fs.readFileSync(filename, "utf8"));
}

function resolveIcon(set, name) {
  const direct = set.icons?.[name];
  if (direct) {
    return {
      ...direct,
      left: direct.left ?? set.left ?? 0,
      top: direct.top ?? set.top ?? 0,
      width: direct.width ?? set.width ?? 16,
      height: direct.height ?? set.height ?? 16,
    };
  }

  const alias = set.aliases?.[name];
  if (!alias) {
    return null;
  }

  const parent = resolveIcon(set, alias.parent);
  return parent
    ? {
        ...parent,
        left: alias.left ?? parent.left,
        top: alias.top ?? parent.top,
        width: alias.width ?? parent.width,
        height: alias.height ?? parent.height,
      }
    : null;
}

function chooseIconName(set, candidates, logicalName) {
  const available = new Set([
    ...Object.keys(set.icons ?? {}),
    ...Object.keys(set.aliases ?? {}),
  ]);

  for (const candidate of candidates) {
    if (available.has(candidate)) {
      return candidate;
    }
  }

  const tokens = logicalName
    .split(/[-_\s]+/)
    .filter((token) => token.length > 1);
  const ranked = [...available]
    .map((name) => ({
      name,
      score: tokens.reduce(
        (score, token) => score + (name.includes(token) ? 1 : 0),
        0,
      ),
    }))
    .filter((entry) => entry.score > 0)
    .sort((left, right) => {
      if (right.score !== left.score) {
        return right.score - left.score;
      }
      return left.name.length - right.name.length;
    });

  return ranked[0]?.name ?? "";
}

function monochromeBody(body, color) {
  return body
    .replace(/currentColor/gi, color)
    .replace(
      /(fill|stroke)="(?!none|transparent|url\()[^"]+"/gi,
      `$1="${color}"`,
    )
    .replace(
      /(fill|stroke)='(?!none|transparent|url\()[^']+'/gi,
      `$1='${color}'`,
    )
    .replace(
      /(fill|stroke):\s*(?!none|transparent|url\()[^;"']+/gi,
      `$1:${color}`,
    );
}

function svgFor(icon, body) {
  const left = icon.left ?? 0;
  const top = icon.top ?? 0;
  const width = icon.width ?? 16;
  const height = icon.height ?? 16;
  return [
    '<svg xmlns="http://www.w3.org/2000/svg"',
    ` viewBox="${left} ${top} ${width} ${height}"`,
    ' preserveAspectRatio="xMidYMid meet">',
    body,
    "</svg>",
    "",
  ].join("");
}


function alignToFour(value) {
  return (value + 3) & ~3;
}

function sfntChecksum(buffer) {
  let sum = 0;
  const paddedLength = alignToFour(buffer.length);

  for (let offset = 0; offset < paddedLength; offset += 4) {
    const value = offset + 4 <= buffer.length
      ? buffer.readUInt32BE(offset)
      : Buffer.concat([buffer.subarray(offset), Buffer.alloc(4)]).readUInt32BE(0);
    sum = (sum + value) >>> 0;
  }

  return sum >>> 0;
}

function woffToTtf(woff) {
  if (woff.length < 44 || woff.toString("ascii", 0, 4) !== "wOFF") {
    throw new Error("The Seti font is not a valid WOFF 1 font.");
  }

  const flavor = woff.readUInt32BE(4);
  const numTables = woff.readUInt16BE(12);
  const totalSfntSize = woff.readUInt32BE(16);
  const directoryOffset = 44;
  const tableDataOffset = 12 + numTables * 16;
  const ttf = Buffer.alloc(totalSfntSize);
  const maximumPowerOfTwo = 2 ** Math.floor(Math.log2(numTables));
  const entrySelector = Math.floor(Math.log2(maximumPowerOfTwo));

  ttf.writeUInt32BE(flavor, 0);
  ttf.writeUInt16BE(numTables, 4);
  ttf.writeUInt16BE(maximumPowerOfTwo * 16, 6);
  ttf.writeUInt16BE(entrySelector, 8);
  ttf.writeUInt16BE(numTables * 16 - maximumPowerOfTwo * 16, 10);

  let outputOffset = tableDataOffset;
  let headOffset = -1;

  for (let index = 0; index < numTables; index += 1) {
    const sourceRecordOffset = directoryOffset + index * 20;
    const targetRecordOffset = 12 + index * 16;
    const tag = woff.toString("ascii", sourceRecordOffset, sourceRecordOffset + 4);
    const sourceOffset = woff.readUInt32BE(sourceRecordOffset + 4);
    const compressedLength = woff.readUInt32BE(sourceRecordOffset + 8);
    const originalLength = woff.readUInt32BE(sourceRecordOffset + 12);
    const originalChecksum = woff.readUInt32BE(sourceRecordOffset + 16);
    const compressed = woff.subarray(sourceOffset, sourceOffset + compressedLength);
    const table = compressedLength < originalLength
      ? zlib.inflateSync(compressed)
      : Buffer.from(compressed);

    if (table.length !== originalLength) {
      throw new Error(`Seti font table ${tag} has an invalid length.`);
    }

    ttf.write(tag, targetRecordOffset, 4, "ascii");
    ttf.writeUInt32BE(originalChecksum, targetRecordOffset + 4);
    ttf.writeUInt32BE(outputOffset, targetRecordOffset + 8);
    ttf.writeUInt32BE(originalLength, targetRecordOffset + 12);
    table.copy(ttf, outputOffset);

    if (tag === "head") {
      headOffset = outputOffset;
    }

    outputOffset = alignToFour(outputOffset + originalLength);
  }

  if (headOffset >= 0) {
    ttf.writeUInt32BE(0, headOffset + 8);
    const adjustment = (0xB1B0AFBA - sfntChecksum(ttf)) >>> 0;
    ttf.writeUInt32BE(adjustment, headOffset + 8);
  }

  return ttf;
}

function setiThemeCandidates() {
  const home = process.env.HOME ?? "";
  const localAppData = process.env.LOCALAPPDATA ?? "";
  const programFiles = process.env.ProgramFiles ?? "";

  return [
    "/Applications/Visual Studio Code.app/Contents/Resources/app/extensions/theme-seti/icons",
    "/Applications/Visual Studio Code - Insiders.app/Contents/Resources/app/extensions/theme-seti/icons",
    "/Applications/Cursor.app/Contents/Resources/app/extensions/theme-seti/icons",
    "/Applications/VSCodium.app/Contents/Resources/app/extensions/theme-seti/icons",
    home && path.join(home, "Applications/Visual Studio Code.app/Contents/Resources/app/extensions/theme-seti/icons"),
    "/usr/share/code/resources/app/extensions/theme-seti/icons",
    "/usr/share/codium/resources/app/extensions/theme-seti/icons",
    "/opt/visual-studio-code/resources/app/extensions/theme-seti/icons",
    localAppData && path.join(localAppData, "Programs/Microsoft VS Code/resources/app/extensions/theme-seti/icons"),
    programFiles && path.join(programFiles, "Microsoft VS Code/resources/app/extensions/theme-seti/icons"),
  ].filter((candidate) => candidate.length > 0);
}

function setiThemeFiles(directory) {
  return {
    directory,
    font: path.join(directory, "seti.woff"),
    theme: path.join(directory, "vs-seti-icon-theme.json"),
  };
}

function missingSetiMessage() {
  return [
    "Archivist could not find the Seti icon theme it needs to verify the vendored icons.",
    `Run npm run icons:fetch-seti to download the pinned copy (VS Code ${setiPin.tag}),`,
    "or set ARCHIVIST_SETI_THEME_DIR to a folder containing seti.woff and",
    "vs-seti-icon-theme.json. Looked in:",
    `  ${fetchedSetiDirectory}`,
    ...setiThemeCandidates().map((candidate) => `  ${candidate}`),
    "Building and running the app does not need this; it uses the committed icons.",
  ].join("\n");
}

function findSetiTheme() {
  // An explicit directory is authoritative: a wrong path must fail rather
  // than silently fall back to whichever editor happens to be installed.
  const configured = process.env.ARCHIVIST_SETI_THEME_DIR ?? "";
  if (configured.length > 0) {
    const source = setiThemeFiles(path.resolve(configured));
    const missing = [source.font, source.theme].filter((file) => !fs.existsSync(file));
    if (missing.length > 0) {
      throw new InputError(
        `ARCHIVIST_SETI_THEME_DIR is set to ${source.directory}, but it does not contain `
          + missing.map((file) => path.basename(file)).join(" or ") + ".",
      );
    }
    return source;
  }

  for (const directory of [fetchedSetiDirectory, ...setiThemeCandidates()]) {
    const source = setiThemeFiles(directory);
    if (fs.existsSync(source.font) && fs.existsSync(source.theme)) {
      return source;
    }
  }

  throw new InputError(missingSetiMessage());
}

function checkSetiPin(source, allowUnpinned) {
  const mismatches = [];
  for (const [name, expected] of Object.entries(setiPin.files)) {
    const actual = crypto.createHash("sha256")
      .update(fs.readFileSync(path.join(source.directory, name)))
      .digest("hex");
    if (actual !== expected) {
      mismatches.push(`  ${name}: SHA-256 ${actual}, pinned ${expected}`);
    }
  }
  if (mismatches.length === 0) {
    return;
  }

  const message = [
    `The Seti theme in ${source.directory} is not the pinned version`,
    `(VS Code ${setiPin.tag}, scripts/icon-inputs.json):`,
    ...mismatches,
  ].join("\n");
  if (!allowUnpinned) {
    throw new InputError(
      `${message}\nRun npm run icons:fetch-seti and unset ARCHIVIST_SETI_THEME_DIR, `
        + "or point it at the pinned files. To adopt a new Seti version, regenerate "
        + "with --allow-unpinned-seti and update the pin.",
    );
  }
  console.warn(`${message}\nContinuing because --allow-unpinned-seti was given.`);
}

function setiDefinitionForFile(theme, fileName, languageId) {
  const normalizedPath = String(fileName || "").replaceAll("\\", "/").toLowerCase();
  const baseName = path.posix.basename(normalizedPath);
  const fileNames = theme.fileNames ?? {};

  if (fileNames[normalizedPath]) {
    return fileNames[normalizedPath];
  }
  if (fileNames[baseName]) {
    return fileNames[baseName];
  }

  const extensionKeys = Object.keys(theme.fileExtensions ?? {})
    .sort((left, right) => right.length - left.length);

  for (const extension of extensionKeys) {
    if (baseName === extension || baseName.endsWith(`.${extension}`)) {
      return theme.fileExtensions[extension];
    }
  }

  const languageDefinition = (theme.languageIds ?? {})[languageId];
  return languageDefinition ?? theme.file ?? "_default";
}

function setiCharacter(value) {
  const match = /^\\([0-9a-f]{4,6})$/i.exec(String(value || ""));
  return match ? String.fromCodePoint(Number.parseInt(match[1], 16)) : "";
}

function escapedGlyph(value) {
  if (!value) {
    return "";
  }

  const codePoint = value.codePointAt(0);
  return codePoint <= 0xFFFF
    ? `\\u${codePoint.toString(16).toUpperCase().padStart(4, "0")}`
    : `\\u{${codePoint.toString(16).toUpperCase()}}`;
}

function generatedSetiRegistry(glyphs, colors) {
  const glyphLines = Object.entries(glyphs)
    .map(([name, glyph]) => `    ${JSON.stringify(name)}: "${escapedGlyph(glyph)}"`)
    .join(",\n");
  const colorLines = Object.entries(colors)
    .map(([name, color]) => `    ${JSON.stringify(name)}: ${JSON.stringify(color)}`)
    .join(",\n");
  const toneLines = Object.entries(tones)
    .map(([name, color]) => `    ${JSON.stringify(name)}: ${JSON.stringify(color)}`)
    .join(",\n");

  return `.pragma library\n\nvar glyphs = {\n${glyphLines}\n}\n\n`
    + `var brandColors = {\n${colorLines}\n}\n\n`
    + `var toneColors = {\n${toneLines}\n}\n\n`
    + `function glyph(name) {\n`
    + `    return glyphs[String(name || "")] || ""\n`
    + `}\n\n`
    + `function color(name, tone) {\n`
    + `    var requestedTone = String(tone || "brand")\n`
    + `    if (requestedTone !== "brand") {\n`
    + `        return toneColors[requestedTone] || toneColors.muted\n`
    + `    }\n`
    + `    return brandColors[String(name || "")] || toneColors.normal\n`
    + `}\n`;
}

class StagedTree {
  constructor(directory) {
    this.directory = directory;
    this.files = [];
  }

  write(relativePath, content) {
    const filename = path.join(this.directory, relativePath);
    fs.mkdirSync(path.dirname(filename), { recursive: true });
    fs.writeFileSync(filename, content);
    this.files.push(relativePath);
  }

  read(relativePath) {
    return fs.readFileSync(path.join(this.directory, relativePath));
  }
}

function assetPath(...parts) {
  return path.posix.join(assetsRelativeDirectory, ...parts);
}

function injectedFault(stage) {
  // Test-only fault injection: ARCHIVIST_VENDOR_ICONS_FAULT=generate fails
  // halfway through generation; publish:<n> fails after n replacements.
  const fault = process.env.ARCHIVIST_VENDOR_ICONS_FAULT ?? "";
  if (fault.length > 0 && fault === stage) {
    throw new Error(`Injected vendor-icons fault at ${stage}.`);
  }
}

function parseArguments(argv) {
  const options = {
    mode: "check",
    force: false,
    allowUnpinnedSeti: false,
    root: defaultRootDirectory,
  };
  let explicitMode = "";

  for (let index = 0; index < argv.length; index += 1) {
    const argument = argv[index];
    if (argument === "--check" || argument === "--write") {
      const mode = argument.slice(2);
      if (explicitMode && explicitMode !== mode) {
        throw new InputError("Use either --check or --write, not both.");
      }
      explicitMode = mode;
      options.mode = mode;
    } else if (argument === "--force") {
      options.force = true;
    } else if (argument === "--allow-unpinned-seti") {
      options.allowUnpinnedSeti = true;
    } else if (argument === "--root") {
      const value = argv[index + 1];
      if (!value) {
        throw new InputError("--root needs a directory.");
      }
      options.root = path.resolve(value);
      index += 1;
    } else if (argument === "-h" || argument === "--help") {
      options.mode = "help";
    } else {
      throw new InputError(`Unknown option: ${argument}`);
    }
  }

  if (options.force && options.mode !== "write") {
    throw new InputError("--force only applies to --write.");
  }

  return options;
}

function readJsonInput(filename, label) {
  let text;
  try {
    text = fs.readFileSync(filename, "utf8");
  } catch (error) {
    throw new InputError(`Could not read ${label} at ${filename}: ${error.message}`);
  }
  try {
    return JSON.parse(text);
  } catch (error) {
    throw new InputError(`${label} at ${filename} is not valid JSON: ${error.message}`);
  }
}

function loadValidatedIconSet(packageName) {
  let filename;
  try {
    filename = require.resolve(`${packageName}/icons.json`);
  } catch {
    throw new InputError(
      `Icon set ${packageName} is not installed. Run npm ci from the repository root.`,
    );
  }

  const set = readJsonInput(filename, `Icon set ${packageName}`);
  if (!set || typeof set.icons !== "object" || set.icons === null) {
    throw new InputError(`Icon set ${packageName} at ${filename} has no icons.`);
  }
  return set;
}

function resolveInputs(rootDirectory, allowUnpinnedSeti) {
  const iconsDirectory = path.join(rootDirectory, iconsRelativeDirectory);
  if (!fs.statSync(iconsDirectory, { throwIfNoEntry: false })?.isDirectory()) {
    throw new InputError(`Icon directory not found: ${iconsDirectory}`);
  }

  const seti = findSetiTheme();
  checkSetiPin(seti, allowUnpinnedSeti);
  const theme = readJsonInput(seti.theme, "Seti theme");
  if (!theme || typeof theme.iconDefinitions !== "object" || theme.iconDefinitions === null) {
    throw new InputError(`Seti theme at ${seti.theme} has no iconDefinitions.`);
  }

  let ttf;
  try {
    ttf = woffToTtf(fs.readFileSync(seti.font));
  } catch (error) {
    throw new InputError(`Seti font at ${seti.font} is invalid: ${error.message}`);
  }

  return {
    rootDirectory,
    iconsDirectory,
    seti,
    theme,
    ttf,
    streamlineFlex: loadValidatedIconSet("@iconify-json/streamline-flex"),
    codicon: loadValidatedIconSet("@iconify-json/codicon"),
  };
}

function vendorUiIcons(tree, streamlineSet, codiconSet) {
  const manifest = {};

  for (const [logicalName, candidates] of Object.entries(uiIcons)) {
    const codiconName = codiconUiIcons[logicalName] ?? "";
    const sourceSet = codiconName.length > 0 ? codiconSet : streamlineSet;
    const sourceName = codiconName.length > 0
      ? codiconName
      : chooseIconName(sourceSet, candidates, logicalName);
    const icon = sourceName ? resolveIcon(sourceSet, sourceName) : null;

    let resolvedName = sourceName;
    let resolvedIcon = icon;
    let resolvedSet = codiconName.length > 0 ? "codicon" : "streamline-flex";

    if (handDrawnUiIcons.has(logicalName)) {
      manifest[logicalName] = "hand-drawn";
      continue;
    }

    if (!resolvedIcon) {
      resolvedName = chooseIconName(
        streamlineSet,
        ["file", "common-file-text", "document"],
        "file",
      );
      resolvedIcon = resolveIcon(streamlineSet, resolvedName);
      resolvedSet = "streamline-flex";
      console.warn(
        `Using generic file icon for unavailable UI icon: ${logicalName}`,
      );
    }

    if (!resolvedIcon) {
      throw new Error("No usable fallback icon was found.");
    }

    manifest[logicalName] = `${resolvedSet}:${resolvedName}`;

    for (const [toneName, color] of Object.entries(tones)) {
      tree.write(
        assetPath("ui", toneName, `${logicalName}.svg`),
        svgFor(resolvedIcon, monochromeBody(resolvedIcon.body, color)),
      );
    }
  }

  return manifest;
}

function vendorLanguageIcons(tree, theme, ttf) {
  const glyphs = {};
  const colors = {};
  const manifest = {};

  tree.write(assetPath("fonts", "seti.ttf"), ttf);

  for (const logicalName of Object.keys(languageIcons)) {
    const representativeFile = setiRepresentativeFiles[logicalName] ?? `file.${logicalName}`;
    const setiLanguageId = setiLanguageIds[logicalName] ?? logicalName;
    const definitionName = (theme.languageIds ?? {})[setiLanguageId]
      ?? setiDefinitionForFile(
        theme,
        representativeFile,
        setiLanguageId,
      );
    const definition = (theme.iconDefinitions ?? {})[definitionName]
      ?? (theme.iconDefinitions ?? {})[theme.file]
      ?? (theme.iconDefinitions ?? {})._default;
    const glyph = setiCharacter(definition?.fontCharacter);

    if (!glyph) {
      console.warn(`No Seti glyph found for ${logicalName}; using generic file icon.`);
      manifest[logicalName] = "fallback:file";
      continue;
    }

    glyphs[logicalName] = glyph;
    colors[logicalName] = definition.fontColor ?? tones.normal;
    manifest[logicalName] = `seti-font:${definitionName}`;
  }

  tree.write(registryRelativePath, generatedSetiRegistry(glyphs, colors));
  return manifest;
}

function readExistingManifest(iconsDirectory) {
  try {
    return JSON.parse(
      fs.readFileSync(path.join(iconsDirectory, assetPath("manifest.json")), "utf8"),
    );
  } catch {
    return null;
  }
}

function generate(inputs, tree, existingManifest) {
  const ui = vendorUiIcons(tree, inputs.streamlineFlex, inputs.codicon);
  injectedFault("generate");
  const languages = vendorLanguageIcons(tree, inputs.theme, inputs.ttf);
  const generatedContentChanged =
    JSON.stringify(existingManifest?.ui ?? null) !== JSON.stringify(ui)
    || JSON.stringify(existingManifest?.languages ?? null) !== JSON.stringify(languages);
  const manifest = {
    generatedAt:
      generatedContentChanged || typeof existingManifest?.generatedAt !== "string"
        ? new Date().toISOString()
        : existingManifest.generatedAt,
    ui,
    languages,
  };
  tree.write(assetPath("manifest.json"), `${JSON.stringify(manifest, null, 2)}\n`);
  return manifest;
}

function listFiles(directory, prefix = "") {
  const entries = fs.readdirSync(path.join(directory, prefix), { withFileTypes: true });
  const files = [];
  for (const entry of entries) {
    if (entry.name.startsWith(".")) {
      continue; // .DS_Store and similar editor/OS litter
    }
    const relativePath = path.posix.join(prefix, entry.name);
    if (entry.isDirectory()) {
      files.push(...listFiles(directory, relativePath));
    } else {
      files.push(relativePath);
    }
  }
  return files;
}

function isHandDrawnAsset(relativePath) {
  const parts = relativePath.split("/");
  if (parts.length !== 4 || parts[0] !== assetsRelativeDirectory || parts[1] !== "ui") {
    return false;
  }
  if (handDrawnOnlyTones.has(parts[2])) {
    return true;
  }
  return Object.hasOwn(tones, parts[2])
    && handDrawnUiIcons.has(path.posix.basename(parts[3], ".svg"));
}

// A file is owned by this script when the generator writes it, or when a
// previous run generated it (listed in the tracked manifest as vendored).
function isPreviouslyGeneratedAsset(relativePath, existingManifest) {
  const parts = relativePath.split("/");
  if (parts.length !== 4 || parts[0] !== assetsRelativeDirectory || parts[1] !== "ui") {
    return false;
  }
  const logicalName = path.posix.basename(parts[3], ".svg");
  const previous = existingManifest?.ui?.[logicalName];
  return Object.hasOwn(tones, parts[2])
    && typeof previous === "string"
    && previous !== "hand-drawn"
    && !handDrawnUiIcons.has(logicalName);
}

function compareTrees(inputs, tree, existingManifest) {
  const generated = new Set(tree.files);
  const result = { changed: [], missing: [], stale: [], unexpected: [], missingHandDrawn: [] };

  for (const relativePath of [...generated].sort()) {
    const target = path.join(inputs.iconsDirectory, relativePath);
    if (!fs.existsSync(target)) {
      result.missing.push(relativePath);
    } else if (!fs.readFileSync(target).equals(tree.read(relativePath))) {
      result.changed.push(relativePath);
    }
  }

  const assetsDirectory = path.join(inputs.iconsDirectory, assetsRelativeDirectory);
  const existing = fs.existsSync(assetsDirectory)
    ? listFiles(inputs.iconsDirectory, assetsRelativeDirectory)
    : [];
  for (const relativePath of existing.sort()) {
    if (generated.has(relativePath) || isHandDrawnAsset(relativePath)) {
      continue;
    }
    if (isPreviouslyGeneratedAsset(relativePath, existingManifest)) {
      result.stale.push(relativePath);
    } else {
      result.unexpected.push(relativePath);
    }
  }

  for (const logicalName of [...handDrawnUiIcons].sort()) {
    for (const toneName of Object.keys(tones)) {
      const relativePath = assetPath("ui", toneName, `${logicalName}.svg`);
      if (!fs.existsSync(path.join(inputs.iconsDirectory, relativePath))) {
        result.missingHandDrawn.push(relativePath);
      }
    }
  }

  return result;
}

function printList(label, files) {
  if (files.length === 0) {
    return;
  }
  const limit = 20;
  console.error(`${label} (${files.length}):`);
  for (const file of files.slice(0, limit)) {
    console.error(`  ${path.posix.join(iconsRelativeDirectory, file)}`);
  }
  if (files.length > limit) {
    console.error(`  ... and ${files.length - limit} more`);
  }
}

function uncommittedChanges(rootDirectory, relativePaths) {
  if (relativePaths.length === 0) {
    return [];
  }
  const repoPaths = relativePaths.map((file) => path.posix.join(iconsRelativeDirectory, file));
  const result = spawnSync(
    "git",
    ["status", "--porcelain=v1", "-z", "--untracked-files=all", "--", ...repoPaths],
    { cwd: rootDirectory, encoding: "utf8" },
  );
  if (result.error || result.status !== 0) {
    throw new InputError(
      `Could not check ${rootDirectory} for uncommitted icon changes with git. `
        + "Re-run with --force to overwrite without that check.",
    );
  }
  return result.stdout
    .split("\0")
    .filter((entry) => entry.length > 3)
    .map((entry) => entry.slice(3));
}

// Replace files in two phases so a failure part-way through restores the
// original tree: first stage every new file next to its target, then swap
// each one in, keeping a backup until all swaps succeeded.
function publish(inputs, tree, replacements, removals) {
  const token = `${process.pid}-${Date.now()}`;
  const staged = [];
  const swapped = [];

  try {
    for (const relativePath of replacements) {
      const target = path.join(inputs.iconsDirectory, relativePath);
      fs.mkdirSync(path.dirname(target), { recursive: true });
      const temporary = `${target}.vendor-new-${token}`;
      fs.writeFileSync(temporary, tree.read(relativePath));
      staged.push({ target, temporary });
    }
    for (const relativePath of removals) {
      staged.push({ target: path.join(inputs.iconsDirectory, relativePath), temporary: null });
    }

    for (const [index, entry] of staged.entries()) {
      injectedFault(`publish:${index}`);
      const backup = `${entry.target}.vendor-old-${token}`;
      const hadOriginal = fs.existsSync(entry.target);
      if (hadOriginal) {
        fs.renameSync(entry.target, backup);
      }
      swapped.push({ ...entry, backup, hadOriginal });
      if (entry.temporary) {
        fs.renameSync(entry.temporary, entry.target);
      }
    }
  } catch (error) {
    for (const entry of swapped.reverse()) {
      if (entry.temporary && fs.existsSync(entry.target) && !fs.existsSync(entry.temporary)) {
        fs.rmSync(entry.target, { force: true });
      }
      if (entry.hadOriginal) {
        fs.renameSync(entry.backup, entry.target);
      }
    }
    for (const entry of staged) {
      if (entry.temporary) {
        fs.rmSync(entry.temporary, { force: true });
      }
    }
    throw new Error(`Publishing failed and the original icons were restored: ${error.message}`);
  }

  for (const entry of swapped) {
    if (entry.hadOriginal) {
      fs.rmSync(entry.backup, { force: true });
    }
  }
}

function usage() {
  return [
    "Usage: node scripts/vendor-icons.mjs [--check | --write [--force]] [--root <repo>]",
    "",
    "  --check   Verify tracked icon assets match the generator (default, read-only).",
    "  --write   Regenerate and replace generated icon assets.",
    "  --force   With --write, overwrite generated files that have uncommitted edits.",
    "  --root    Repository root to verify or write (default: this checkout).",
    "  --allow-unpinned-seti",
    "            Accept a Seti theme whose checksums differ from scripts/icon-inputs.json.",
    "",
    "Seti is looked up in ARCHIVIST_SETI_THEME_DIR (only, when set), then",
    `${path.relative(defaultRootDirectory, fetchedSetiDirectory)} (npm run icons:fetch-seti),`,
    "then standard VS Code, Cursor and VSCodium install locations.",
  ].join("\n");
}

function run(argv) {
  const options = parseArguments(argv);
  if (options.mode === "help") {
    console.log(usage());
    return 0;
  }

  const inputs = resolveInputs(options.root, options.allowUnpinnedSeti);
  const existingManifest = readExistingManifest(inputs.iconsDirectory);
  const stagingDirectory = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-icons-"));

  try {
    const tree = new StagedTree(stagingDirectory);
    const manifest = generate(inputs, tree, existingManifest);
    const comparison = compareTrees(inputs, tree, existingManifest);
    const summary = `${Object.keys(manifest.ui).length} UI icons and `
      + `${Object.keys(manifest.languages).length} language/brand icons`;
    console.log(`Using Seti theme from ${inputs.seti.directory}`);

    if (comparison.missingHandDrawn.length > 0) {
      printList("Hand-drawn icons are missing; restore them from git", comparison.missingHandDrawn);
      return 1;
    }

    const outOfDate = [...comparison.changed, ...comparison.missing, ...comparison.stale];

    if (options.mode === "check") {
      if (outOfDate.length === 0 && comparison.unexpected.length === 0) {
        console.log(`Vendored icons match the generator (${summary}).`);
        return 0;
      }
      console.error("Vendored icons do not match the generator. Nothing was changed.");
      printList("Differs from generated output", comparison.changed);
      printList("Missing generated files", comparison.missing);
      printList("No longer generated", comparison.stale);
      printList(
        "Not generated and not registered as hand-drawn (add to handDrawnUiIcons or remove)",
        comparison.unexpected,
      );
      console.error("Review the differences, then run npm run icons:vendor to regenerate.");
      return 1;
    }

    if (outOfDate.length === 0) {
      console.log(`Vendored icons are already up to date (${summary}).`);
    } else {
      if (!options.force) {
        const dirty = uncommittedChanges(inputs.rootDirectory, outOfDate);
        if (dirty.length > 0) {
          console.error("Refusing to overwrite icon files with uncommitted changes. Nothing was changed.");
          printList("Uncommitted", dirty.map((file) => path.posix.relative(iconsRelativeDirectory, file)));
          console.error("Commit or discard those edits, or re-run with --force.");
          return 1;
        }
      }
      publish(
        inputs,
        tree,
        [...comparison.changed, ...comparison.missing],
        comparison.stale,
      );
      console.log(
        `Vendored ${summary}: ${comparison.changed.length} updated, `
          + `${comparison.missing.length} added, ${comparison.stale.length} removed.`,
      );
    }

    if (comparison.unexpected.length > 0) {
      printList("Left in place (not generated, not registered as hand-drawn)", comparison.unexpected);
    }
    return 0;
  } finally {
    fs.rmSync(stagingDirectory, { recursive: true, force: true });
  }
}

try {
  process.exitCode = run(process.argv.slice(2));
} catch (error) {
  if (error instanceof InputError) {
    console.error(`vendor-icons: ${error.message}`);
    console.error("Nothing was changed.");
  } else {
    console.error(error);
    console.error("vendor-icons failed. Nothing was changed.");
  }
  process.exitCode = 1;
}
