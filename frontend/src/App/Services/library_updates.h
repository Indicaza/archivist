#pragma once

#include <QObject>
#include <QString>

#include <functional>

class ChatStore;
class LibraryStore;

namespace Knowledge
{
class KnowledgeService;
}

namespace Retrieval
{
class SemanticIndexService;
}

// Keeps what is derived from Library files in step with them (M1 10d).
//
// One owner for the events that used to be wired one by one in main.cpp.
// Each change reaches each derived store once:
//
//   event                      file list   semantic index   Living Wiki
//   scan finishes                  -            sync            note
//   file saved                     -            sync            note
//   file moved or renamed          -             -              note
//   AI edit applied or undone   refresh*        sync            note
//   Wiki pages/claims changed      -            sync             -
//
//   * only when the edited Library is the one shown.
//
// Moves and renames don't touch the semantic index: vectors belong to chunk
// text, and search reads each chunk's current path (see RETRIEVAL.md).
// The Wiki is also told when a chat starts or stops streaming, so librarian
// jobs wait for it.
//
// The derived stores are reached through Targets so tests can count calls;
// targetsFor() gives the real ones. main.cpp creates this after the stores
// and services it names, so it is destroyed before them.
class LibraryUpdates final : public QObject
{
    Q_OBJECT

public:
    struct Targets
    {
        std::function<void(const QString &libraryId)> syncSemanticIndex;
        std::function<void(const QString &libraryId)> noteWikiSourcesChanged;
        std::function<void(bool busy)> setWikiBusy;
    };

    LibraryUpdates(LibraryStore &library, ChatStore &chat, Targets targets, QObject *parent = nullptr);

    [[nodiscard]] static Targets targetsFor(Knowledge::KnowledgeService &wiki, Retrieval::SemanticIndexService &semanticIndex);

    // Approved Wiki pages and claims join the semantic index.
    void watchKnowledge(Knowledge::KnowledgeService &wiki);

private:
    void filesChanged(const QString &libraryId, bool semantic);

    LibraryStore &m_library;
    ChatStore &m_chat;
    Targets m_targets;
};
