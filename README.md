<p align="center">
  <img src="./assets/Mnemosyne.png" alt="Mnemosyne, the memory of Archivist" width="100%">
</p>

# Archivist

Archivist is a desktop workspace for projects you keep coming back to. Open your code, notes, and research alongside an AI conversation. When you return, your files, chats, and layout are where you left them.

The goal is simple. You should be able to put a project down for a month and pick it back up without explaining it all over again.

## What you can do

- **Bring related folders together.** Keep a codebase and its design notes in one workspace, even if they live in different places on disk.
- **Ask questions about your files.** Inspect the passages Archivist sent to the model and open the originals to check an answer.
- **Build a project wiki.** Background librarians suggest updates, flag conflicting claims, and point out stale sources. You decide what goes into the wiki.
- **Work beside the conversation.** Edit code, run a terminal, and arrange files and chats side by side.

## Where it runs

Archivist is in active development, and there is no packaged release yet: you build it from source.

| | Status |
| --- | --- |
| macOS (Apple silicon) | Used day to day. Builds, native tests and the desktop smoke check pass in CI |
| Ubuntu 24.04 | Builds, native tests and the smoke check pass in CI under Xvfb. Not yet tried on a physical desktop |
| Windows 11 | Builds, native tests and the smoke check pass in CI and on a Windows 11 desktop |

[Platforms](docs/platforms.md) has the details and what each system needs.

## Run it on macOS

You'll need Git, Xcode Command Line Tools, [Homebrew](https://brew.sh/), and [Node.js 24](https://nodejs.org/) with npm 10 or newer.

```sh
brew install qt cmake ninja
git clone https://github.com/Indicaza/archivist.git
cd archivist
npm ci
npm run doctor
npm run dev
```

`npm run doctor` is read-only: it names anything missing and how to fix it. The first `npm run dev` builds the editor and desktop app. Keep the terminal open while you work, and press **Ctrl+C** there to stop Archivist. On Ubuntu or Windows, follow the [quick start](docs/development.md#quick-start) for your system.

To check a change, run the fast checks and the native tests:

```sh
npm run check:fast
npm run test:native
```

If something goes wrong, see [Troubleshooting](docs/development.md#troubleshooting).

## Try it with a project

Choose **Set up a project** on the home screen and add a folder you know well. Archivist calls each folder a *Library*. A *Collection* groups the Libraries, chats, and layout for one project.

You can browse files and search by keyword offline. The first time Archivist opens, Home offers three ways in: start a conversation (no folder needed), open a folder, or set up your workspace (what you do, a starting view, connecting AI). Every step can be skipped, and Settings > Appearance > Run setup again brings it back. For AI chat, open Settings (the gear in the top bar, or Cmd+, / Ctrl+,), choose **AI Providers** and paste an OpenAI key, or point Archivist at a local model server. Pasting tests the key. After it passes, choose **Save key**, **Replace key** or the session-only option if no keyring is available. Developers can still set `OPENAI_API_KEY` in the shell before `npm run dev`; Settings shows which source is in use. Press F1 (or the Help button beside the gear) to search short lessons, such as putting a terminal beside your work, or to take a quick tour. Start with a question you can verify.

> Where does this project save its data? Show me the files that explain how it works.

Your files stay on disk. AI chat sends your request and selected context to OpenAI. Optional semantic search also sends indexed text to OpenAI to generate embeddings.

## Built with

- **C++20 and Qt 6** for the desktop app, with QML for the interface.
- **SQLite and FTS5** for local project data and full-text search.
- **Monaco and xterm.js** for the editor and terminal, bundled with TypeScript and Vite.

## Learn more

- [Development guide](docs/development.md): commands, isolated profiles and troubleshooting.
- [Architecture](docs/ARCHITECTURE.md): the layers, the domains and where each behaviour lives.
- [Contributing](CONTRIBUTING.md): how to make a change and what a pull request records.
- [Agent guide](AGENTS.md): the rules coding agents follow in this repository.
- [Known gaps](docs/tech-debt.md): owner decisions, manual checks and deferred technical debt.
- [How search works](frontend/src/Core/Domains/Retrieval/RETRIEVAL.md) and the [Living Wiki](frontend/src/Core/Domains/Knowledge/KNOWLEDGE.md).
