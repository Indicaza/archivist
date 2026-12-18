#include "App/Services/library_updates.h"

#include "App/Domains/Chat/chat_store.h"
#include "App/Domains/Library/library_store.h"
#include "Core/Domains/Knowledge/knowledge_service.h"
#include "Core/Domains/Retrieval/semantic_index_service.h"

LibraryUpdates::LibraryUpdates(LibraryStore &library, ChatStore &chat, Targets targets, QObject *parent)
    : QObject(parent)
    , m_library(library)
    , m_chat(chat)
    , m_targets(std::move(targets))
{
    // A finished scan may have changed any indexed chunk.
    connect(&m_library, &LibraryStore::scanningChanged, this, [this]() {
        if (!m_library.scanning()) {
            filesChanged(m_library.selectedLibraryId(), true);
        }
    });
    connect(&m_library, &LibraryStore::fileSaved, this, [this](const QString &libraryId) {
        filesChanged(libraryId, true);
    });
    // LibraryStore only reports moves and renames in the Library it shows.
    connect(&m_library, &LibraryStore::fileMoved, this, [this]() {
        filesChanged(m_library.selectedLibraryId(), false);
    });
    connect(&m_library, &LibraryStore::fileRenamed, this, [this]() {
        filesChanged(m_library.selectedLibraryId(), false);
    });

    // An approved or undone AI edit rewrote files on disk.
    connect(&m_chat, &ChatStore::editTransactionSynchronized, this, [this](const QString &libraryId) {
        if (m_library.selectedLibraryId() == libraryId) {
            m_library.refreshSelectedFiles();
        }
        filesChanged(libraryId, true);
    });
    connect(&m_chat, &ChatStore::activeRunChanged, this, [this]() {
        if (m_targets.setWikiBusy) {
            m_targets.setWikiBusy(!m_chat.activeRunId().isEmpty());
        }
    });
}

LibraryUpdates::Targets LibraryUpdates::targetsFor(Knowledge::KnowledgeService &wiki, Retrieval::SemanticIndexService &semanticIndex)
{
    return {
        [&semanticIndex](const QString &libraryId) { semanticIndex.sync(libraryId); },
        [&wiki](const QString &libraryId) { wiki.noteLibraryChanged(libraryId); },
        [&wiki](bool busy) { wiki.setInteractiveBusy(busy); },
    };
}

void LibraryUpdates::watchKnowledge(Knowledge::KnowledgeService &wiki)
{
    connect(&wiki, &Knowledge::KnowledgeService::knowledgeChanged, this, [this](const QString &libraryId) {
        if (m_targets.syncSemanticIndex) {
            m_targets.syncSemanticIndex(libraryId);
        }
    });
}

void LibraryUpdates::filesChanged(const QString &libraryId, bool semantic)
{
    if (libraryId.isEmpty()) {
        return;
    }
    if (semantic && m_targets.syncSemanticIndex) {
        m_targets.syncSemanticIndex(libraryId);
    }
    if (m_targets.noteWikiSourcesChanged) {
        m_targets.noteWikiSourcesChanged(libraryId);
    }
}
