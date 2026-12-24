.pragma library

// Shared by every Hat tip: once one has shown, moving straight to another
// portrait shows its tip without the wait, as system tooltips do.
var lastClosed = 0

function warm() {
    return Date.now() - lastClosed < 1500
}

function cooled() {
    lastClosed = Date.now()
}
