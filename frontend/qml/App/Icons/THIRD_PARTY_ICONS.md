# Third-party icon assets

Archivist vendors a selected subset of icons during development with
`scripts/vendor-icons.mjs`.

## Streamline Flex Free

- Author: Streamline
- Source: https://www.streamlinehq.com/
- Package: `@iconify-json/streamline-flex`
- License: Creative Commons Attribution 4.0 International (CC BY 4.0)

## Visual Studio Code Codicons

- Project: Codicons
- Source: https://github.com/microsoft/vscode-codicons
- Package: `@iconify-json/codicon`
- License: Creative Commons Attribution 4.0 International (CC BY 4.0)

## Seti UI file icons

- Project: Seti UI
- Source: https://github.com/jesseweed/seti-ui
- Distribution: `seti.woff` and `vs-seti-icon-theme.json` from VS Code's built-in `theme-seti` extension, converted to `Assets/fonts/seti.ttf` and `GeneratedSetiRegistry.js` during asset generation
- Pinned version: VS Code 1.151.0 (`microsoft/vscode` commit `b0a88f1ae0e77a6c2f8c67a67ff4f514ab307a97`, `extensions/theme-seti/icons`). VS Code 1.120.0 through 1.151.0 ship identical files. VS Code records the upstream as `jesseweed/seti-ui` commit `2d6c5e68b4ded73c92dac291845ee44e1182d511`. The SHA-256 checksums are in `scripts/icon-inputs.json`, and `npm run icons:fetch-seti` downloads and verifies them.
- License: MIT
- Usage: the official Seti icon font and mappings used by VS Code's Explorer

## File Icons

- Project: File Icons
- Source: https://github.com/file-icons/icons
- Package: `@iconify-json/file-icons`
- License: ISC
- Usage: fallback coverage for file types Seti does not define

## Devicon

- Project: Devicon
- Source: https://github.com/devicons/devicon
- Package: `@iconify-json/devicon-plain`
- License: MIT
- Usage: reserved for larger language and technology surfaces

Product and technology logos remain the property of their respective owners.
They are used only for identification.
