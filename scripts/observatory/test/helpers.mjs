import { spawnSync } from "node:child_process";
import { mkdtemp } from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import { Writable } from "node:stream";

export function tempDir() {
  return mkdtemp(path.join(os.tmpdir(), "observatory-test-"));
}

// Why a Clang test can't run here, or false when it can: clang++ must be
// installed and able to compile against this machine's C++ standard library.
// (Windows runners ship an LLVM older than their MSVC headers accept.)
let clangSkipReason;
export function clangUnavailable() {
  if (clangSkipReason !== undefined) return clangSkipReason;
  const version = spawnSync("clang++", ["--version"], { stdio: "ignore" });
  if (version.status !== 0) return (clangSkipReason = "clang++ not installed");
  const compile = spawnSync("clang++", ["-std=c++20", "-fsyntax-only", "-x", "c++", "-"], { input: "#include <map>\n#include <string>\nint main() {}\n", encoding: "utf8" });
  if (compile.status !== 0) {
    const firstError = (compile.stderr ?? "").split(/\r?\n/).find((line) => /error/.test(line)) ?? "unknown error";
    return (clangSkipReason = `clang++ can't compile the standard library here: ${firstError.trim()}`);
  }
  return (clangSkipReason = false);
}

// A log stream that keeps everything in memory.
export function memoryLog() {
  const chunks = [];
  const stream = new Writable({
    write(chunk, _encoding, done) {
      chunks.push(String(chunk));
      done();
    },
  });
  stream.text = () => chunks.join("");
  return stream;
}

// A phase that runs a short inline Node script.
export function nodePhase(name, source, extra = {}) {
  return { name, command: process.execPath, args: ["-e", source], ...extra };
}
