.pragma library

// The Explorer's file tree, as data (M1 10b).
//
// ExplorerDock.qml owns selection, focus, expansion state and scrolling.
// This file owns everything that turns the Library's catalog and Git status
// into rows: folders from paths, Git decorations on files and their parent
// folders, ignored paths, missing files, ordering and filtering. It touches
// no QML objects, so scripts/test-explorer-tree.mjs runs it under Node
// against the fixtures in scripts/fixtures/explorer-tree/.
//
// A node is
//   { id, parentId, title, glyph, iconId, folder, fileId, relativePath,
//     muted, warning, gitStatus, gitCount }
// with ids "folder:<path>" and "file:<fileId>". Top-level nodes have
// parentId "".

// "a\\b", "./a/b/", "a//b" all become "a/b".
function normalizedPath(value) {
    return String(value || "")
        .split("\\").join("/")
        .replace(/^\.\//, "")
        .replace(/\/{2,}/g, "/")
        .replace(/^\/+|\/+$/g, "")
}

function gitStatusPriority(status) {
    switch (String(status || "")) {
    case "conflicted": return 60
    case "deleted": return 50
    case "renamed": return 40
    case "added": return 30
    case "untracked": return 20
    case "modified": return 10
    case "ignored": return 1
    default: return 0
    }
}

function strongerGitStatus(currentStatus, candidateStatus) {
    return gitStatusPriority(candidateStatus) > gitStatusPriority(currentStatus)
        ? String(candidateStatus || "")
        : String(currentStatus || "")
}

// What a folder shows for the changes beneath it. Conflicts win; a folder
// whose changes are all untracked (or all added) says so; any other mix of
// changes reads as modified.
function dominantFolderStatus(aggregate) {
    var statuses = (aggregate || ({})).statuses || ({})
    var conflictedCount = Number(statuses.conflicted || 0)
    var untrackedCount = Number(statuses.untracked || 0)
    var addedCount = Number(statuses.added || 0)
    var changedCount = Number(statuses.modified || 0)
        + Number(statuses.renamed || 0)
        + Number(statuses.deleted || 0)

    if (conflictedCount > 0) {
        return "conflicted"
    }
    if (untrackedCount > 0 && addedCount === 0 && changedCount === 0) {
        return "untracked"
    }
    if (addedCount > 0 && untrackedCount === 0 && changedCount === 0) {
        return "added"
    }
    if (changedCount > 0 || addedCount > 0 || untrackedCount > 0) {
        return "modified"
    }
    return ""
}

var placeholderGlyphs = {
    "ts": "TS", "tsx": "TX", "js": "JS", "jsx": "JX", "qml": "Q",
    "cpp": "C+", "cc": "C+", "cxx": "C+", "c": "C", "h": "H", "hpp": "H+",
    "py": "PY", "rs": "RS", "go": "GO", "java": "JV", "cs": "C#",
    "swift": "SW", "kt": "KT", "md": "MD", "markdown": "MD", "json": "{}",
    "yaml": "Y", "yml": "Y", "toml": "T", "xml": "<>", "html": "<>",
    "css": "#", "scss": "S#", "less": "L#", "sh": "SH", "bash": "SH",
    "sql": "DB", "pdf": "P", "png": "IM", "jpg": "IM", "jpeg": "IM",
    "gif": "IM", "webp": "IM", "svg": "SV", "txt": "T"
}

function placeholderGlyphForFile(fileName, extension) {
    var suffix = String(extension || "").toLowerCase()
    if (suffix.charAt(0) === ".") {
        suffix = suffix.slice(1)
    }
    if (suffix.length === 0) {
        var name = String(fileName || "")
        var dot = name.lastIndexOf(".")
        suffix = dot >= 0 ? name.slice(dot + 1).toLowerCase() : ""
    }
    return placeholderGlyphs.hasOwnProperty(suffix) ? placeholderGlyphs[suffix] : "·"
}

function pathParts(relativePath) {
    return normalizedPath(relativePath).split("/").filter(function(part) {
        return part.length > 0
    })
}

// Builds the tree from the Library's catalog.
//   source.directories  catalog folder paths (folders with no files show too)
//   source.files        [{ id, name, relativePath, extension, status }];
//                       a status other than "available" means the file is
//                       missing on disk, shown muted with a warning
//   source.gitEntries   [{ path, status, directory }]
//   iconIdFor           ({ fileName, extension }) -> icon id
// Returns { nodes, childrenByParent, folderIds }.
function buildNodes(source, iconIdFor) {
    var input = source || ({})
    var nodes = []
    var folderIds = ({})
    var gitByPath = ({})
    var folderGit = ({})
    var ignoredDirectoryPaths = ({})

    function pathIsIgnored(relativePath) {
        var parts = pathParts(relativePath)
        for (var index = 0; index < parts.length; index += 1) {
            if (ignoredDirectoryPaths[parts.slice(0, index + 1).join("/")] === true) {
                return true
            }
        }
        return false
    }

    // Counts a change against each folder above it (and the entry itself
    // when it is a folder). Ignored entries decorate leaf files only; they
    // never give a parent folder a status.
    function aggregateFolderStatus(entryPath, status, includesDirectory) {
        if (status === "ignored") {
            return
        }
        var parts = pathParts(entryPath)
        if (!includesDirectory) {
            parts.pop()
        }
        for (var index = 0; index < parts.length; index += 1) {
            var directoryPath = parts.slice(0, index + 1).join("/")
            var aggregate = folderGit[directoryPath] || { count: 0, statuses: ({}) }
            aggregate.count += 1
            aggregate.statuses[status] = Number(aggregate.statuses[status] || 0) + 1
            folderGit[directoryPath] = aggregate
        }
    }

    var gitEntries = input.gitEntries || []
    for (var gitIndex = 0; gitIndex < gitEntries.length; gitIndex += 1) {
        var gitEntry = gitEntries[gitIndex] || ({})
        var gitPath = normalizedPath(gitEntry.path)
        var gitState = String(gitEntry.status || "")
        if (gitPath.length === 0 || gitState.length === 0) {
            continue
        }
        gitByPath[gitPath] = strongerGitStatus(gitByPath[gitPath], gitState)
        if (gitState === "ignored" && gitEntry.directory === true) {
            ignoredDirectoryPaths[gitPath] = true
        }
        aggregateFolderStatus(gitPath, gitState, gitEntry.directory === true)
    }

    // Adds any missing folders along the path; returns the deepest one's id.
    function appendDirectoryPath(relativePath) {
        var parts = pathParts(relativePath)
        var parentId = ""
        for (var index = 0; index < parts.length; index += 1) {
            var directoryPath = parts.slice(0, index + 1).join("/")
            var directoryId = "folder:" + directoryPath
            if (folderIds[directoryId] !== true) {
                folderIds[directoryId] = true
                var aggregate = folderGit[directoryPath] || ({})
                nodes.push({
                    id: directoryId,
                    parentId: parentId,
                    title: parts[index],
                    glyph: "",
                    iconId: "folder",
                    folder: true,
                    fileId: "",
                    relativePath: directoryPath,
                    muted: false,
                    warning: false,
                    gitStatus: dominantFolderStatus(aggregate),
                    gitCount: Number(aggregate.count || 0)
                })
            }
            parentId = directoryId
        }
        return parentId
    }

    var directories = input.directories || []
    for (var directoryIndex = 0; directoryIndex < directories.length; directoryIndex += 1) {
        appendDirectoryPath(String(directories[directoryIndex] || ""))
    }

    var files = input.files || []
    for (var fileIndex = 0; fileIndex < files.length; fileIndex += 1) {
        var file = files[fileIndex]
        var relativePath = normalizedPath(file.relativePath || file.name || "")
        var separator = relativePath.lastIndexOf("/")
        var parentId = appendDirectoryPath(separator >= 0 ? relativePath.slice(0, separator) : "")
        var fileGitStatus = String(gitByPath[relativePath] || "")
        if (fileGitStatus.length === 0 && pathIsIgnored(relativePath)) {
            fileGitStatus = "ignored"
        }
        nodes.push({
            id: "file:" + String(file.id),
            parentId: parentId,
            title: String(file.name || relativePath),
            glyph: placeholderGlyphForFile(file.name, file.extension),
            iconId: iconIdFor ? iconIdFor({ fileName: file.name, extension: file.extension }) : "file",
            folder: false,
            fileId: String(file.id),
            relativePath: relativePath,
            muted: file.status !== "available",
            warning: file.status !== "available",
            gitStatus: fileGitStatus,
            gitCount: 0
        })
    }

    // Folders before files, then by title, within each parent.
    nodes.sort(function(left, right) {
        if (left.parentId !== right.parentId) {
            return left.parentId.localeCompare(right.parentId)
        }
        if (left.folder !== right.folder) {
            return left.folder ? -1 : 1
        }
        return left.title.localeCompare(right.title)
    })

    var childrenByParent = ({})
    for (var nodeIndex = 0; nodeIndex < nodes.length; nodeIndex += 1) {
        var node = nodes[nodeIndex]
        if (!childrenByParent[node.parentId]) {
            childrenByParent[node.parentId] = []
        }
        childrenByParent[node.parentId].push(node)
    }

    return { nodes: nodes, childrenByParent: childrenByParent, folderIds: folderIds }
}

// The expanded set without folders that no longer exist.
function keptExpanded(expandedNodeIds, folderIds) {
    var kept = ({})
    for (var id in expandedNodeIds) {
        if (expandedNodeIds[id] === true && folderIds[id] === true) {
            kept[id] = true
        }
    }
    return kept
}

// Where the selection lands after a rebuild: the same node if it still
// exists (a moved file keeps its id, so it stays selected at its new path),
// otherwise nothing.
function selectionAfterRebuild(nodes, selectedNodeId) {
    for (var index = 0; index < nodes.length; index += 1) {
        if (nodes[index].id === selectedNodeId) {
            return {
                nodeId: selectedNodeId,
                path: String(nodes[index].relativePath || nodes[index].title)
            }
        }
    }
    return { nodeId: "", path: "" }
}

// The rows the list shows, top to bottom.
//   tree              buildNodes' result (childrenByParent is used)
//   state.expanded    { folderId: true }
//   state.query       filter text; matches titles case-insensitively and
//                     shows every folder on the way to a match, expanded
//   state.selectedNodeId
//   state.activeFileId  the file open in the editor, or "" when it belongs to
//                     another Library
function visibleRows(tree, state) {
    var childrenByParent = (tree || ({})).childrenByParent || ({})
    var options = state || ({})
    var expanded = options.expanded || ({})
    var query = String(options.query || "").trim().toLowerCase()
    var selectedNodeId = String(options.selectedNodeId || "")
    var activeFileId = String(options.activeFileId || "")
    var matchCache = ({})
    var rows = []

    function nodeMatches(node) {
        return query.length === 0 || node.title.toLowerCase().indexOf(query) !== -1
    }

    function subtreeMatches(nodeId) {
        if (matchCache[nodeId] !== undefined) {
            return matchCache[nodeId]
        }
        var children = childrenByParent[nodeId] || []
        for (var index = 0; index < children.length; index += 1) {
            if (nodeMatches(children[index]) || subtreeMatches(children[index].id)) {
                matchCache[nodeId] = true
                return true
            }
        }
        matchCache[nodeId] = false
        return false
    }

    function appendChildren(parentId, depth) {
        var children = childrenByParent[parentId] || []
        for (var index = 0; index < children.length; index += 1) {
            var node = children[index]
            if (query.length > 0 && !nodeMatches(node) && !subtreeMatches(node.id)) {
                continue
            }
            var isFolder = node.folder === true
            var fileId = String(node.fileId || "")
            rows.push({
                nodeId: node.id,
                itemTitle: node.title,
                itemGlyph: node.glyph,
                itemIconId: String(node.iconId || "file"),
                itemDepth: depth,
                itemSelected: selectedNodeId === node.id,
                itemMuted: node.muted === true,
                itemFolder: isFolder,
                itemFileId: fileId,
                itemRelativePath: String(node.relativePath || ""),
                itemExpanded: isFolder && expanded[node.id] === true,
                itemWarning: node.warning === true,
                itemGitStatus: String(node.gitStatus || ""),
                itemGitCount: Number(node.gitCount || 0),
                itemActive: !isFolder && fileId.length > 0 && fileId === activeFileId
            })
            if (isFolder && (query.length > 0 || expanded[node.id] === true)) {
                appendChildren(node.id, depth + 1)
            }
        }
    }

    appendChildren("", 0)
    return rows
}
