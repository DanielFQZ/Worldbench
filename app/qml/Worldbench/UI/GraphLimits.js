.pragma library

// The standalone graph UI has no editor context. Keep preflight in step with
// the core checks for both plain and expanded terrain graphs.
function terrainNodes() { return 128 }
function terrainLinks() { return 384 }
function terrainFits(nodes, links) {
    return nodes <= terrainNodes() && links <= terrainLinks()
}
