import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { build, buildEnvironment, resolveConfiguration } from "./native-config.mjs";

const [action, ...args] = process.argv.slice(2);
const test = action === "test";
if ((!test && action !== "install") || (args.length && (test || args.length !== 2 || args[0] !== "--prefix" || !args[1]))) {
  throw new Error("Usage: forge.mjs test | install [--prefix <directory>]");
}
const config = resolveConfiguration("forge");
const status = build(config, [test ? "forge-core-test" : "archivist-forge"]);
if (status) process.exit(status);

function run(command, parameters) {
  const result = spawnSync(command, parameters, { stdio: "inherit", env: buildEnvironment() });
  if (result.error) throw result.error;
  if (result.status !== 0) process.exit(result.status ?? 1);
}

if (test) {
  run("ctest", ["--test-dir", config.buildDirectory, "-C", config.buildType, "--no-tests=error", "--output-on-failure"]);
} else {
  const home = os.homedir();
  const data = process.env.XDG_DATA_HOME || path.join(home, ".local", "share");
  const defaults = {
    darwin: path.join(home, "Applications"),
    win32: path.join(process.env.LOCALAPPDATA || path.join(home, "AppData", "Local"), "Programs", "Archivist Forge"),
    linux: path.join(home, ".local", "opt", "archivist-forge"),
  };
  const prefix = path.resolve(args[1] || defaults[process.platform]);
  const bin = process.platform === "darwin" ? "archivist-forge.app/Contents/MacOS" : process.platform === "win32" ? "." : "bin";
  const suffix = process.platform === "win32" ? ".exe" : "";
  const gui = path.join(prefix, bin, "archivist-forge" + suffix);
  const cli = path.join(prefix, bin, "archivist-forge-cli" + suffix);
  run("cmake", ["--install", config.buildDirectory, "--config", config.buildType, "--prefix", prefix]);
  for (const file of [gui, cli]) fs.accessSync(file, fs.constants.X_OK);
  if (process.platform === "darwin") {
    const bundle = path.join(prefix, "archivist-forge.app");
    // cmake --install signed it (packaging/macos/DeployBundle.cmake).
    run("codesign", ["--verify", "--deep", "--strict", bundle]);
    // Both programs must load Qt from the bundle, not from the build machine.
    for (const file of [gui, cli]) {
      const linked = spawnSync("otool", ["-L", file], { encoding: "utf8" });
      if (linked.status !== 0) throw new Error("otool failed for " + file + ": " + linked.stderr);
      const outside = linked.stdout.split("\n").slice(1).map((line) => line.trim().split(" (")[0])
        .filter((library) => library.startsWith("/") && !library.startsWith("/System/") && !library.startsWith("/usr/lib/"));
      if (outside.length) throw new Error(file + " links libraries outside the bundle: " + outside.join(", "));
    }
  }
  if (process.platform === "win32") {
    // With only Windows' own folders on PATH: every DLL the programs need
    // must be beside them, not borrowed from the build machine.
    const system = process.env.SystemRoot || "C:\\Windows";
    const env = { ...process.env, PATH: [path.join(system, "System32"), system].join(";") };
    delete env.Path;
    const help = spawnSync(cli, ["--help"], { stdio: "inherit", env });
    if (help.error) throw help.error;
    if (help.status !== 0) {
      throw new Error("The installed archivist-forge-cli does not start without the build machine's PATH (exit " + help.status + "): a DLL is missing beside it.");
    }
  } else {
    run(cli, ["--help"]);
  }
  if (process.platform === "linux" && !args.length) {
    const applications = path.join(data, "applications");
    fs.mkdirSync(applications, { recursive: true });
    const exec = gui.replaceAll("%", "%%").replace(/["$`\\]/g, "\\$&").replaceAll("\\", "\\\\");
    fs.writeFileSync(path.join(applications, "archivist-forge.desktop"), [
      "[Desktop Entry]", "Type=Application", "Name=Archivist Forge", 'Exec="' + exec + '"',
      "Icon=" + path.join(prefix, "share/archivist-forge/forge-icon.svg"), "Terminal=false", "Categories=Development;", "",
    ].join("\n"));
  }
  console.log("Installed", gui, "and", cli);
}
