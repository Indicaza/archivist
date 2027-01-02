#pragma once

#include <QFileSystemWatcher>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

class LibraryStore final : public QObject
{
    Q_OBJECT

    Q_PROPERTY(QVariantList libraries READ libraries NOTIFY librariesChanged)
    Q_PROPERTY(QString selectedLibraryId READ selectedLibraryId NOTIFY selectedLibraryIdChanged)
    Q_PROPERTY(QVariantMap selectedLibrary READ selectedLibrary NOTIFY selectedLibraryChanged)
    Q_PROPERTY(QVariantList files READ files NOTIFY filesChanged)
    Q_PROPERTY(QVariantList directories READ directories NOTIFY directoriesChanged)
    Q_PROPERTY(QVariantMap latestScan READ latestScan NOTIFY latestScanChanged)
    Q_PROPERTY(QVariantMap gitStatus READ gitStatus NOTIFY gitStatusChanged)
    Q_PROPERTY(bool loadingGitStatus READ loadingGitStatus NOTIFY loadingGitStatusChanged)
    Q_PROPERTY(QString activeFileLibraryId READ activeFileLibraryId NOTIFY activeFileLibraryChanged)
    Q_PROPERTY(QVariantMap activeFileLibrary READ activeFileLibrary NOTIFY activeFileLibraryChanged)
    Q_PROPERTY(QString activeFileRootPath READ activeFileRootPath NOTIFY activeFileLibraryChanged)
    Q_PROPERTY(QString selectedFileId READ selectedFileId NOTIFY selectedFileIdChanged)
    Q_PROPERTY(QVariantMap selectedFile READ selectedFile NOTIFY selectedFileChanged)
    Q_PROPERTY(QVariantMap filePreview READ filePreview NOTIFY filePreviewChanged)
    Q_PROPERTY(bool loadingLibraries READ loadingLibraries NOTIFY loadingLibrariesChanged)
    Q_PROPERTY(bool loadingFiles READ loadingFiles NOTIFY loadingFilesChanged)
    Q_PROPERTY(bool loadingFilePreview READ loadingFilePreview NOTIFY loadingFilePreviewChanged)
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)
    Q_PROPERTY(bool movingFile READ movingFile NOTIFY movingFileChanged)
    Q_PROPERTY(bool mutatingEntry READ mutatingEntry NOTIFY mutatingEntryChanged)
    Q_PROPERTY(bool savingFile READ savingFile NOTIFY savingFileChanged)
    Q_PROPERTY(bool creatingLibrary READ creatingLibrary NOTIFY creatingLibraryChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)
    Q_PROPERTY(QString filePreviewError READ filePreviewError NOTIFY filePreviewErrorChanged)
    Q_PROPERTY(QString fileSaveError READ fileSaveError NOTIFY fileSaveErrorChanged)

public:
    explicit LibraryStore(QObject *parent = nullptr);

    [[nodiscard]] QVariantList libraries() const;
    [[nodiscard]] QString selectedLibraryId() const;
    [[nodiscard]] QVariantMap selectedLibrary() const;
    [[nodiscard]] QVariantList files() const;
    [[nodiscard]] QVariantList directories() const;
    [[nodiscard]] QVariantMap latestScan() const;
    [[nodiscard]] QVariantMap gitStatus() const;
    [[nodiscard]] bool loadingGitStatus() const;
    [[nodiscard]] QString activeFileLibraryId() const;
    [[nodiscard]] QVariantMap activeFileLibrary() const;
    [[nodiscard]] QString activeFileRootPath() const;
    [[nodiscard]] QString selectedFileId() const;
    [[nodiscard]] QVariantMap selectedFile() const;
    [[nodiscard]] QVariantMap filePreview() const;
    [[nodiscard]] bool loadingLibraries() const;
    [[nodiscard]] bool loadingFiles() const;
    [[nodiscard]] bool loadingFilePreview() const;
    [[nodiscard]] bool scanning() const;
    [[nodiscard]] bool movingFile() const;
    [[nodiscard]] bool mutatingEntry() const;
    [[nodiscard]] bool savingFile() const;
    [[nodiscard]] bool creatingLibrary() const;
    [[nodiscard]] QString errorMessage() const;
    [[nodiscard]] QString filePreviewError() const;
    [[nodiscard]] QString fileSaveError() const;

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void createLibrary(const QUrl &folderUrl);
    Q_INVOKABLE void selectLibrary(const QString &libraryId);
    Q_INVOKABLE void selectLibraryAndScan(const QString &libraryId);
    Q_INVOKABLE void refreshSelectedFiles();
    Q_INVOKABLE void refreshSelectedGitStatus();
    Q_INVOKABLE void scanSelectedLibrary();
    Q_INVOKABLE void moveFile(const QString &fileId, const QString &targetDirectory);
    Q_INVOKABLE void createEntry(
        const QString &parentDirectory,
        const QString &name,
        bool directory
    );
    Q_INVOKABLE void renameFile(const QString &fileId, const QString &name);
    Q_INVOKABLE void duplicateFile(const QString &fileId, const QString &name);
    Q_INVOKABLE void revealEntry(const QString &relativePath);
    Q_INVOKABLE void revealEntryFromLibrary(
        const QString &libraryId,
        const QString &relativePath
    );
    Q_INVOKABLE void copyEntryPath(
        const QString &libraryId,
        const QString &relativePath,
        bool absolute
    );
    Q_INVOKABLE void previewFile(const QString &fileId);
    Q_INVOKABLE void previewFileFromLibrary(
        const QString &libraryId,
        const QString &fileId,
        const QVariantMap &file
    );
    Q_INVOKABLE void previewFilePathFromLibrary(
        const QString &libraryId,
        const QString &relativePath
    );
    Q_INVOKABLE void saveFileContent(
        const QString &fileId,
        const QString &content,
        const QString &expectedModifiedAt
    );
    // Saves one editor document into its own Library, whatever is selected.
    Q_INVOKABLE void saveDocumentContent(
        const QString &libraryId,
        const QString &fileId,
        const QString &content,
        const QString &expectedModifiedAt
    );
    // Selects a Library, shows its stored catalog at once, then rescans it in
    // the background so files changed while it was away (by an agent, a
    // terminal, another app) replace the stored view.
    Q_INVOKABLE void selectLibraryAndReconcile(const QString &libraryId);
    // Adds or updates one Library in the list without reloading every Library.
    Q_INVOKABLE void includeLibrary(const QVariantMap &library);
    Q_INVOKABLE void clearFilePreview();
    // Library Search: file names and paths, and the words inside indexed
    // files, in the given Libraries. Keyword only (no provider), off the UI
    // thread; answers with librarySearchFinished.
    Q_INVOKABLE void searchLibraries(const QString &query, const QStringList &libraryIds);

    // Automatic preparation indexes scanned files in the background. While
    // it is not running (it failed to start), a scan indexes them itself so
    // keyword search keeps working. Off until main.cpp says it runs.
    void setBackgroundIndexing(bool enabled) { m_backgroundIndexing = enabled; }
    [[nodiscard]] bool backgroundIndexing() const { return m_backgroundIndexing; }

signals:
    // A scan of `libraryId` finished (the Library shown when it started,
    // which may no longer be the one shown).
    void scanFinished(const QString &libraryId, bool ok);
    void librarySearchFinished(const QString &query, const QVariantMap &result, const QString &error);
    void librariesChanged();
    void selectedLibraryIdChanged();
    void selectedLibraryChanged();
    void filesChanged();
    void directoriesChanged();
    void latestScanChanged();
    void gitStatusChanged();
    void loadingGitStatusChanged();
    void activeFileLibraryChanged();
    void selectedFileIdChanged();
    void selectedFileChanged();
    void filePreviewChanged();
    void loadingLibrariesChanged();
    void loadingFilesChanged();
    void loadingFilePreviewChanged();
    void scanningChanged();
    void movingFileChanged();
    void mutatingEntryChanged();
    void savingFileChanged();
    void creatingLibraryChanged();
    void libraryCreated(const QVariantMap &library);
    void fileMoved(const QString &fileId, const QString &relativePath);
    void entryCreated(
        const QString &kind,
        const QString &relativePath,
        const QString &fileId
    );
    void fileRenamed(
        const QString &fileId,
        const QString &relativePath,
        const QString &name
    );
    void fileDuplicated(
        const QString &fileId,
        const QString &relativePath,
        const QString &name
    );
    void entryRevealed(const QString &relativePath);
    void fileSaved(
        const QString &libraryId,
        const QString &fileId,
        const QVariantMap &preview
    );
    void fileSaveFailed(
        const QString &libraryId,
        const QString &fileId,
        const QString &message
    );
    void errorMessageChanged();
    void filePreviewErrorChanged();
    void fileSaveErrorChanged();

private:
    void fetchAppState();
    void startLibrarySelection(const QString &libraryId);
    void rebuildFileWatchers();
    void scheduleExternalFileReload();
    void scheduleLibraryRescan();
    void scheduleGitStatusRefresh();
    [[nodiscard]] QString selectedLibraryRootPath() const;
    [[nodiscard]] QString selectedFileAbsolutePath() const;
    void setLibraries(const QVariantList &libraries);
    void setSelectedLibraryId(const QString &libraryId);
    void applyCatalog(const QVariantMap &catalog);
    void setFiles(const QVariantList &files);
    void setDirectories(const QVariantList &directories);
    void setLatestScan(const QVariantMap &latestScan);
    void setGitStatus(const QVariantMap &gitStatus);
    void setLoadingGitStatus(bool loading);
    void setActiveFileLibraryId(const QString &libraryId);
    void setSelectedFile(const QVariantMap &file);
    void setSelectedFileId(const QString &fileId);
    void setFilePreview(const QVariantMap &preview);
    void setLoadingLibraries(bool loading);
    void setLoadingFiles(bool loading);
    void setLoadingFilePreview(bool loading);
    void setScanning(bool scanning);
    void setMovingFile(bool moving);
    void setMutatingEntry(bool mutating);
    void setSavingFile(bool saving);
    void setCreatingLibrary(bool creating);
    void setErrorMessage(const QString &message);
    void setFilePreviewError(const QString &message);
    void setFileSaveError(const QString &message);
    void upsertLibrary(const QVariantMap &library);
    [[nodiscard]] bool containsLibrary(const QString &libraryId) const;
    [[nodiscard]] bool containsFile(const QString &fileId) const;

    QFileSystemWatcher m_fileWatcher;
    QTimer m_externalFileReloadTimer;
    QTimer m_libraryRescanTimer;
    QTimer m_gitStatusRefreshTimer;
    QTimer m_watcherSuppressionTimer;
    QVariantList m_libraries;
    QString m_selectedLibraryId;
    QString m_pendingScanLibraryId;
    QString m_pendingLibrarySelectionId;
    QString m_queuedLibrarySelectionId;
    quint64 m_fileRequestRevision = 0;
    quint64 m_gitStatusRequestRevision = 0;
    quint64 m_previewPathRequestRevision = 0;
    QVariantList m_files;
    QVariantList m_directories;
    QVariantMap m_latestScan;
    QVariantMap m_gitStatus;
    QString m_activeFileLibraryId;
    QString m_selectedFileId;
    QVariantMap m_selectedFile;
    QVariantMap m_filePreview;
    bool m_loadingLibraries = false;
    bool m_loadingFiles = false;
    bool m_loadingGitStatus = false;
    bool m_loadingFilePreview = false;
    bool m_scanning = false;
    // The Library the running scan catalogs, and whether a file-list refresh
    // asked for while it ran must still happen once it lands.
    QString m_scanLibraryId;
    bool m_refreshAfterScan = false;
    bool m_backgroundIndexing = false;
    bool m_movingFile = false;
    bool m_mutatingEntry = false;
    bool m_savingFile = false;
    bool m_creatingLibrary = false;
    QString m_errorMessage;
    QString m_filePreviewError;
    QString m_fileSaveError;
    QString m_fileToReloadAfterScanId;
    QString m_reconcileLibraryId;
    QSet<QString> m_savesInFlight;
};
