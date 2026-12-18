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

## Run it on macOS

Archivist is in active development. macOS is the current desktop target. Native tests also run on Linux. Linux and Windows desktop support is planned.

You'll need Git, Xcode Command Line Tools, [Homebrew](https://brew.sh/), and [Node.js 24](https://nodejs.org/) with npm 10 or newer.

```sh
brew install qt cmake ninja
git clone https://github.com/Indicaza/archivist.git
cd archivist
npm ci
npm run dev
```

The first launch builds the editor and desktop app. Keep the terminal open while you work. Press **Ctrl+C** there to stop Archivist.

## Try it with a project

Choose **Set up a project** on the home screen and add a folder you know well. Archivist calls each folder a *Library*. A *Collection* groups the Libraries, chats, and layout for one project.

You can browse files and search by keyword offline. For AI chat, set `OPENAI_API_KEY` in your shell before running `npm run dev`. Start with a question you can verify.

> Where does this project save its data? Show me the files that explain how it works.

Your files stay on disk. AI chat sends your request and selected context to OpenAI. Optional semantic search also sends indexed text to OpenAI to generate embeddings.

## Built with

- **C++20 and Qt 6** for the desktop app, with QML for the interface.
- **SQLite and FTS5** for local project data and full-text search.
- **Monaco and xterm.js** for the editor and terminal, bundled with TypeScript and Vite.

[Development guide](docs/development.md) · [Contributing](CONTRIBUTING.md) · [How search works](frontend/src/Core/Domains/Retrieval/RETRIEVAL.md) · [Living Wiki](frontend/src/Core/Domains/Knowledge/KNOWLEDGE.md)
