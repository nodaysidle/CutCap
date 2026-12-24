.pragma library

// After "None", the order matches the style uniform in transition.frag.
var options = [
    { text: "None", value: "none" },
    { text: "Fade", value: "fade" },
    { text: "Dissolve", value: "dissolve" },
    { text: "Wipe left", value: "wipeleft" },
    { text: "Wipe right", value: "wiperight" },
    { text: "Slide left", value: "slideleft" },
    { text: "Slide right", value: "slideright" }
]

function indexOf(kind) {
    return Math.max(0, options.findIndex(option => option.value === kind))
}
