import path from "node:path";
import { appExecutableCandidates } from "./app-launcher.mjs";

export function isQmlRuntimeFile(name) {
  if (typeof name !== "string" || !name.length) return false;
  return /\.(qml|js|mjs|svg|json|png|jpg|jpeg|webp|gif|ttf|otf|qsb)$/i.test(name);
}

export function sourceQmlDirectory(root) {
  return path.join(root, "frontend", "qml");
}

// The debug app on macOS (bundle), Linux and Windows; see app-launcher.mjs.
export function qtBinaryCandidates(root) {
  return appExecutableCandidates(root);
}
