# Sourced by the shell launchers. Same rule as scripts/runtime-paths.mjs
# (M1 7e): ARCHIVIST_RUNTIME_DIR, then <ARCHIVIST_PROFILE_DIR>/runtime, then
# <checkout>/runtime. Expects ROOT to be the checkout. Sets RUNTIME_DIR,
# LOG_DIR and LEGACY_RUNTIME_DIR (backend/data/runtime, read only by the stop
# script to stop an app an older version launched).
if [[ -n "${ARCHIVIST_RUNTIME_DIR:-}" ]]; then
  RUNTIME_DIR="$ARCHIVIST_RUNTIME_DIR"
elif [[ -n "${ARCHIVIST_PROFILE_DIR:-}" ]]; then
  RUNTIME_DIR="$ARCHIVIST_PROFILE_DIR/runtime"
else
  RUNTIME_DIR="$ROOT/runtime"
fi
LOG_DIR="$RUNTIME_DIR/logs"
LEGACY_RUNTIME_DIR="$ROOT/backend/data/runtime"
