.pragma library

// One quiet line for what a reply did, from its run's tool records
// (AIRunWork in Core): "Read 12 files · 2 searches · Ran 2 commands, 3 tests
// passed". Empty when the reply used no tools.

function plural(count, one, many) {
    return count + " " + (count === 1 ? one : many)
}

function label(work) {
    var value = work || ({})
    var parts = []
    var files = Number(value.files || 0)
    var searches = Number(value.searches || 0)
    var commands = Number(value.commands || 0)
    var passed = Number(value.testsPassed || 0)
    var testsFailed = Number(value.testsFailed || 0)
    var commandsFailed = Number(value.commandsFailed || 0)
    var networkAllowed = Number(value.commandsNetworkAllowed || 0)
    var unsandboxed = Number(value.commandsUnsandboxed || 0)
    var gitReads = Number(value.gitReads || 0)
    var edits = Number(value.edits || 0)
    var failed = Number(value.failed || 0)
    var skills = value.skills && value.skills.length !== undefined ? value.skills : []

    if (files > 0) {
        parts.push("Read " + plural(files, "file", "files"))
    }
    if (searches > 0) {
        parts.push(plural(searches, "search", "searches"))
    }
    if (commands > 0) {
        var ran = "Ran " + plural(commands, "command", "commands")
        // What was enforced, when it isn't the quiet default (a sandbox
        // with no network).
        if (unsandboxed > 0) {
            ran += " without a sandbox"
        } else if (networkAllowed > 0) {
            ran += " with network"
        }
        if (passed + testsFailed > 0) {
            ran += ", " + plural(passed, "test", "tests") + " passed"
            if (testsFailed > 0) {
                ran += ", " + testsFailed + " failed"
            }
        } else if (commandsFailed > 0) {
            ran += ", " + commandsFailed + " failed"
        }
        parts.push(ran)
    }
    if (gitReads > 0) {
        parts.push("checked Git")
    }
    if (edits > 0) {
        parts.push("proposed " + plural(edits, "edit", "edits"))
    }
    if (skills.length > 0) {
        parts.push((skills.length === 1 ? "skill " : "skills ") + skills.join(", "))
    }
    if (failed > 0) {
        parts.push(plural(failed, "tool error", "tool errors"))
    }
    if (parts.length === 0) {
        return ""
    }
    var text = parts.join(" · ")
    return text.charAt(0).toUpperCase() + text.slice(1)
}

// Warning tint when something the reply ran didn't succeed.
function troubled(work) {
    var value = work || ({})
    return Number(value.failed || 0) > 0
        || Number(value.testsFailed || 0) > 0
        || Number(value.commandsFailed || 0) > 0
}
