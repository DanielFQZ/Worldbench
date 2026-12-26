.pragma library

// Shared chrome tokens. Terrain, material thumbnails and axis colours are data,
// not theme colours, and deliberately do not use these tokens.
var window = "#202020"
var panel = "#282828"
var raised = "#303030"
var field = "#1d1d1d"
var hover = "#3b3b3b"
var border = "#424242"
var divider = "#191919"
var text = "#e2e2e2"
var secondary = "#b3b3b3"
var muted = "#959595"
var disabled = "#707070"
var accent = "#709fe3"
var selection = "#354c6c"
var selectionHover = "#42618a"
var warning = "#e4bb7c"
var success = "#85bf9c"
var closeHover = "#b33b4a"
var closePressed = "#963542"
var radius = 3
var fontSize = 13
var smallFontSize = 12
var controlHeight = 28
var outlinerHeight = 24
var panelInset = 12
var panelGap = 10
var rowGap = 6
var headingHeight = 40
var headingSize = 16
var headingIconSize = 24
var placementHeight = 42
var actionWidth = 30
var helpDelay = 350
var progressTrack = "#15191f"
var progressFill = "#479cff"
var invalid = "#ff967f"
var dragGhost = "#d5202c3b"
var nodeBody = "#292b2f"
var nodeBorder = "#484b50"
var nodeSocket = "#94bdec"
var graphCardZoom = .50
var graphLabelZoom = .20
var graphCaptionHeight = 14
// Within a 96-unit row, reserve 36 units for the block and at least four
// for separation from the next row. The label stops growing at screen size.
function graphCaptionScale(zoom) { return Math.min(1, 56 * zoom / graphCaptionHeight) }
function graphHeaderHeight(zoom) { return Math.min(68, Math.max(34, 22 / Math.max(.15, zoom))) }
