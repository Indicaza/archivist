// The bash to run the repository's shell scripts with.
//
// On Windows a bare "bash" is often WSL's launcher in System32, which fails
// with "execvpe(/bin/bash) failed" when no Linux distribution is installed.
// Use the bash that ships with Git for Windows instead, found from Git.
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";

let cached = null;

export function bashCommand({ platform = process.platform } = {}) {
  if (platform !== "win32") {
    return "bash";
  }
  if (cached) {
    return cached;
  }
  const execPath = spawnSync("git", ["--exec-path"], { encoding: "utf8" }).stdout?.trim() ?? "";
  // <Git>/mingw64/libexec/git-core -> <Git>/bin/bash.exe
  const gitBash = execPath ? path.resolve(execPath, "..", "..", "..", "bin", "bash.exe") : "";
  cached = gitBash && fs.existsSync(gitBash) ? gitBash : "bash";
  return cached;
}
