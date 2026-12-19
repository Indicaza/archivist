// Builds the desktop app (debug configuration) without Bash:
// configure if needed, then build. `npm run build:frontend` runs this.
//
//   node scripts/native-build.mjs [debug|release] [target ...]
import { build, resolveConfiguration } from "./native-config.mjs";

const [name = "debug", ...targets] = process.argv.slice(2).filter((value) => !value.startsWith("--"));

try {
  process.exitCode = build(resolveConfiguration(name), targets);
} catch (error) {
  console.error(`native-build: ${error.message}`);
  process.exitCode = 1;
}
