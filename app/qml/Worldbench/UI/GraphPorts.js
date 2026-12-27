.pragma library

// Keep connected sockets at every zoom level, even on unselected nodes.
function visible(ports, expanded, connected) {
    return expanded ? ports : ports.filter((port, i) => i === 0 || connected.includes(port))
}
