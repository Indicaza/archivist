.pragma library

function shortSha(sha) { return sha ? String(sha).substring(0, 7) : "" }

function sourceSha(installation) {
    const s = installation && installation.source ? installation.source : {}
    return s.builtSha || s.sha || ""
}

function sourceLabel(installation) {
    const s = installation && installation.source ? installation.source : {}
    if (s.kind === "pr") return "PR #" + (s.pr ? s.pr.number : s.ref)
    if (s.kind === "worktree") return s.label || "worktree"
    return s.label || s.ref || shortSha(s.sha)
}

function sourceIcon(kind) {
    return kind === "pr" ? "pr" : kind === "commit" ? "commit" : kind === "worktree" ? "worktree" : "branch"
}

function verification(installation) {
    const v = installation && installation.verification ? installation.verification : {}
    const art = installation && installation.artifact ? installation.artifact.sha256 : ""
    if (v.status === "running") return { tone: "info", text: "Verifying", icon: "clock" }
    if (v.status === "passed" && v.artifactSha256 === art) return { tone: "good", text: "Verified", icon: "check" }
    if (v.status === "passed") return { tone: "warn", text: "Artifact changed", icon: "warning" }
    if (v.status === "failed") return { tone: "bad", text: "Checks failed", icon: "cross" }
    return { tone: "neutral", text: "Not verified", icon: "dot" }
}

function installationTone(installation) {
    if (!installation) return "neutral"
    if (installation.state === "broken") return "bad"
    if (installation.runtime && installation.runtime.running) return "good"
    return "neutral"
}

function operationTone(state) {
    return state === "succeeded" ? "good" : state === "failed" ? "bad" : state === "interrupted" ? "warn"
        : state === "cancelled" ? "neutral" : state === "running" ? "copper" : "info"
}

function operationState(state) {
    return ({ queued: "Queued", running: "Running", succeeded: "Done", failed: "Failed", cancelled: "Cancelled", interrupted: "Interrupted" })[state] || state
}

function kindLabel(kind) {
    return ({ build: "Build", verify: "Verify", promote: "Promote", rollback: "Roll back", recover: "Recover", import: "Import", cleanup: "Clean up" })[kind] || kind
}

function stageProgress(op) {
    const stages = op && op.stages ? op.stages : []
    let done = 0
    let fraction = 0
    for (let i = 0; i < stages.length; ++i) {
        if (stages[i].state === "done" || stages[i].state === "skipped") done += 1
        else if (stages[i].state === "running" && stages[i].total > 0) fraction = stages[i].done / stages[i].total
    }
    return stages.length ? (done + fraction) / stages.length : 0
}

function runningStage(op) {
    const stages = op && op.stages ? op.stages : []
    for (let i = 0; i < stages.length; ++i)
        if (stages[i].state === "running") return stages[i]
    return null
}

// "ubuntu 24.04 (xcb)" from a verification's platform description.
function platformName(platform) {
    if (!platform) return ""
    if (typeof platform === "string") return platform
    const os = platform.os === "macos" ? "macOS" : platform.os === "windows" ? "Windows" : (platform.os || "")
    return (os + " " + (platform.osVersion || "")).trim() + (platform.display ? " (" + platform.display + ")" : "")
}
