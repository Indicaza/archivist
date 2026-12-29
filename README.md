<p align="center">
  <img src="./assets/Mnemosyne.png" alt="Mnemosyne, the memory of Archivist" width="100%">
</p>

# Archivist

Archivist is a local-first AI workspace for people who build things. Keep conversations, files, evidence and tools together on your desktop so you can put a project down for a month and pick it up without explaining it all again.

## What you can do

- Open a folder as a *Library*. Search by keyword offline, ask questions and follow citations back to the files.
- Review proposed wiki updates and file edits before accepting them.
- Arrange an editor, terminal and conversation side by side. Experiment with specialized agents in [Studio](frontend/src/Core/Domains/Studio/STUDIO.md) ([screenshot](docs/images/studio-workbench.png)).

We're building toward [developing Archivist inside Archivist](docs/ROADMAP.md). Our current focus is everyday chat, reliable tools and collaboration. See [what exists and what needs testing](docs/FEATURES.md).

## Where it runs

Pre-alpha. Build from source. These are [test targets](docs/platforms.md) with historical results, not release guarantees.

| Platform | Evidence |
| --- | --- |
| macOS (Apple silicon) | Daily development and desktop tests. Intel awaits verification |
| Windows 11 x64 | Desktop build, tests and smoke check |
| Ubuntu 24.04 x64 | Tests and smoke under Xvfb. Physical desktop awaits verification |

## Run it on macOS

Start with Git, Xcode Command Line Tools, [Homebrew](https://brew.sh/), Node 24 and npm 10+. For Windows or Linux, use the [platform quick start](docs/development.md#quick-start).

```sh
brew install qt cmake ninja
git clone https://github.com/Indicaza/archivist.git
cd archivist
npm ci
npm run doctor
profile="$(mktemp -d)" && echo "$profile" && ARCHIVIST_PROFILE_DIR="$profile" npm run dev
```

Doctor reports missing dependencies. The last command builds and starts the desktop app in a fresh temporary profile. It prints the directory first. Set `ARCHIVIST_PROFILE_DIR` to that path to reuse the session before the OS clears it. Press Ctrl+C to stop. [Troubleshooting](docs/development.md#troubleshooting)

Try a folder of sample files. **Settings → AI Providers** connects OpenAI or a compatible local server. Check the endpoint before sending anything. Chat sends the request and selected context to the provider. Optional remote embeddings also send indexed text. Press F1 for lessons.

## Contribute

Run `npm run onboard`, then read [Contributing](CONTRIBUTING.md) and find an assignment in [Issues](https://github.com/Indicaza/archivist/issues) or on the [development board](https://github.com/users/Indicaza/projects/2) (requires access). Follow the [project guide](docs/project.md). With an [AI assistant](docs/assistants.md), try this prompt.

> Read AGENTS.md. Help me set up Archivist and suggest one available task I can verify today. Wait for my choice before claiming it.

Run `npm run check:fast` before a PR. For native work, focus `npm run test:native` as described in the [development guide](docs/development.md).

## Learn more

[Documentation](docs/README.md) · [Vision](docs/VISION.md) · [Architecture](docs/ARCHITECTURE.md) · [Agent guide](AGENTS.md)

C++20, Qt 6 and QML drive the desktop app. SQLite and FTS5 store and search local records. TypeScript and Vite bundle Monaco and xterm.js.
