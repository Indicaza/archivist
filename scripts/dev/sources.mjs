// Match explicit paths and filenames against a trusted Git tree. Never open the
// supplied paths or turn issue text into shell arguments.
export function relatedPaths(body, tracked) {
  const mentioned = new Set(body.match(/[\w./-]+\.(?:cpp|h|qml|mjs|js|ts|md|json|yml|yaml|sql|cmake|txt)\b|scripts\/qt-context/g) ?? []);
  return tracked.filter(file => mentioned.has(file) || mentioned.has(file.split("/").at(-1))).slice(0, 20);
}
