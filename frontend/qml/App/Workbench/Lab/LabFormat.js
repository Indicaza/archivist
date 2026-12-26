.pragma library

// Words and numbers for the Intelligence Lab views. Results are plain
// records (results.json); this only decides how they read.

function verdictWord(verdict) {
    switch (String(verdict)) {
    case "better": return "Better"
    case "worse": return "Worse"
    case "rejected": return "Rejected"
    case "trade-off": return "Trade-off"
    case "no clear difference": return "No clear difference"
    case "not enough evidence": return "Not enough evidence"
    case "incomplete": return "Incomplete"
    case "more efficient": return "More efficient"
    }
    return String(verdict || "")
}

// A shape for each verdict, so it never rests on colour alone.
function verdictGlyph(verdict) {
    switch (String(verdict)) {
    case "better": return "+"
    case "more efficient": return "\u2193"
    case "worse": return "\u2212"
    case "rejected": return "\u00d7"
    case "trade-off": return "\u00b1"
    case "no clear difference": return "="
    case "not enough evidence": return "?"
    case "incomplete": return "\u2026"
    }
    return "\u00b7"
}

// One line on what the verdict means, for tooltips and the results header.
function verdictMeaning(verdict) {
    switch (String(verdict)) {
    case "better": return "Quality improved on matched cases, and no gate failed."
    case "more efficient": return "Cheaper or faster, with quality shown not to be worse. Not a quality gain."
    case "worse": return "Quality or efficiency regressed on matched cases."
    case "rejected": return "A gate failed."
    case "trade-off": return "Some measures improved and others regressed."
    case "no clear difference": return "The differences are within noise or too small to matter."
    case "not enough evidence": return "Too few matched cases to say."
    case "incomplete": return "Not every planned trial was evaluated, so there is no winner."
    }
    return ""
}

// The run's answer in one sentence, before any card: which candidates beat
// the baseline, and how far the evidence goes. Never names a winner from an
// incomplete run.
function runAnswer(comparisons, labelOf) {
    if (!comparisons || comparisons.length === 0) {
        return ""
    }
    var incomplete = comparisons.filter(function(c) { return c.verdict === "incomplete" })
    if (incomplete.length > 0) {
        return "Incomplete: not every planned trial was evaluated, so no candidate is declared better. Resume the run to finish it."
    }
    var better = comparisons.filter(function(c) { return c.verdict === "better" }).map(labelOf)
    var efficient = comparisons.filter(function(c) { return c.verdict === "more efficient" }).map(labelOf)
    var parts = []
    if (better.length > 0) {
        parts.push((better.length === 1 ? better[0] + " beat" : better.join(" and ") + " beat") + " the baseline.")
    }
    if (efficient.length > 0) {
        parts.push(efficient.join(" and ") + (efficient.length === 1 ? " is" : " are") + " cheaper or faster at no measurable loss in quality.")
    }
    if (parts.length === 0) {
        parts.push("No candidate beat the baseline.")
    }
    var confirmatory = comparisons.every(function(c) { return c.evidence === "confirmatory" })
    parts.push(confirmatory ? "Confirmatory: measured on held-out cases."
                            : "Exploratory: development cases only. Confirm on held-out cases before relying on it.")
    return parts.join(" ")
}

function verdictColor(theme, verdict) {
    switch (String(verdict)) {
    case "better":
    case "more efficient": return theme.success
    case "worse":
    case "rejected": return theme.danger
    case "trade-off": return theme.warning
    }
    return theme.mutedText
}

function statusWord(status) {
    switch (String(status)) {
    case "queued": return "Waiting"
    case "preparing": return "Preparing"
    case "running": return "Running"
    case "evaluating": return "Judging"
    case "completed": return "Completed"
    case "failed": return "Failed"
    case "cancelled": return "Cancelled"
    case "stopped": return "Stopped by a limit"
    case "interrupted": return "Interrupted"
    }
    return String(status || "")
}

function isActive(status) {
    var value = String(status)
    return value === "queued" || value === "preparing" || value === "running" || value === "evaluating"
}

function statusColor(theme, status) {
    switch (String(status)) {
    case "completed": return theme.success
    case "failed": return theme.danger
    case "stopped":
    case "interrupted": return theme.warning
    case "cancelled": return theme.mutedText
    }
    return theme.accentBright
}

function metricInfo(catalog, id) {
    for (var index = 0; index < (catalog || []).length; index += 1) {
        if (catalog[index].id === id) {
            return catalog[index]
        }
    }
    return { id: id, label: id, unit: "", group: String(id).split(".")[0], higherIsBetter: true, kind: "measured" }
}

function number(value, unit) {
    var v = Number(value)
    if (isNaN(v)) {
        return "–"
    }
    switch (String(unit)) {
    case "ratio": return Math.round(v * 100) + "%"
    case "ms": return v >= 1000 ? (v / 1000).toFixed(1) + " s" : Math.round(v) + " ms"
    case "micros":
    case "usd-micros": return money(v)
    case "tokens":
    case "count":
        return Math.abs(v) >= 10000 ? (v / 1000).toFixed(1) + "k" : (Math.abs(v) >= 100 ? Math.round(v).toString() : (Math.round(v * 10) / 10).toString())
    case "score": return v.toFixed(2)
    }
    return Math.abs(v) >= 100 ? Math.round(v).toString() : (Math.round(v * 100) / 100).toString()
}

function signedNumber(value, unit) {
    var v = Number(value)
    if (isNaN(v)) {
        return "–"
    }
    var text = number(Math.abs(v), unit)
    if (String(unit) === "ratio") {
        text = Math.round(Math.abs(v) * 100) + " pts"
    }
    return (v > 0 ? "+" : v < 0 ? "−" : "±") + text
}

function money(micros) {
    var value = Number(micros || 0) / 1000000
    if (value === 0) {
        return "$0"
    }
    return "$" + (value >= 1 ? value.toFixed(2) : value.toFixed(4))
}

// Usage a provider didn't report is unknown, never 0.
function measured(value, format) {
    if (value === undefined || value === null) {
        return "unknown"
    }
    return format(value)
}

function tokens(value) {
    var v = Number(value || 0)
    if (v >= 1000000) {
        return (v / 1000000).toFixed(1) + "M"
    }
    if (v >= 10000) {
        return Math.round(v / 1000) + "k"
    }
    if (v >= 1000) {
        return (v / 1000).toFixed(1) + "k"
    }
    return Math.round(v).toString()
}

function duration(ms) {
    var seconds = Math.round(Number(ms || 0) / 1000)
    if (seconds < 60) {
        return seconds + " s"
    }
    var minutes = Math.floor(seconds / 60)
    return minutes + " min " + (seconds % 60) + " s"
}

function when(iso) {
    if (!iso) {
        return ""
    }
    var date = new Date(iso)
    var now = new Date()
    var minutes = Math.round((now - date) / 60000)
    if (minutes < 1) {
        return "just now"
    }
    if (minutes < 60) {
        return minutes + " min ago"
    }
    if (minutes < 60 * 24 && date.getDate() === now.getDate()) {
        return Qt.formatTime(date, "h:mm AP")
    }
    return Qt.formatDate(date, "MMM d") + ", " + Qt.formatTime(date, "h:mm AP")
}

// Mean of a metric over trial summaries.
function mean(trials, metric) {
    var sum = 0
    var count = 0
    for (var index = 0; index < trials.length; index += 1) {
        var metrics = trials[index].metrics || {}
        if (metrics[metric] !== undefined) {
            sum += Number(metrics[metric])
            count += 1
        }
    }
    return count === 0 ? NaN : sum / count
}

function kindLabel(kind) {
    switch (String(kind)) {
    case "instructions": return "Instructions"
    case "current-request": return "Question"
    case "conversation-history": return "History"
    case "conversation-recall": return "Recall"
    case "attachment": return "Attachments"
    case "library-evidence": return "Library evidence"
    case "wiki-knowledge": return "Wiki"
    case "memory": return "Memory"
    case "tool-results": return "Tool results"
    case "user-context": return "Hat and profile"
    }
    return String(kind)
}

// One colour per variant: the baseline stays neutral, candidates take quiet
// distinct hues (never success/danger, which mean verdicts here).
var series = ["#b7aad2", "#79c0ff", "#e0a96d", "#7ccfb8", "#d98fb4", "#a3b86c", "#c9b27c", "#8fa5d9"]

function seriesColor(theme, index) {
    if (index <= 0) {
        return theme.mutedText
    }
    return series[(index - 1) % series.length]
}

// Correctness 0..1 as a cell colour: danger through neutral to success.
function scoreColor(theme, value) {
    var v = Number(value)
    if (isNaN(v)) {
        return "transparent"
    }
    var tint = v >= 0.5 ? theme.success : theme.danger
    var strength = Math.abs(v - 0.5) * 2
    return Qt.rgba(tint.r, tint.g, tint.b, 0.10 + 0.30 * strength)
}
