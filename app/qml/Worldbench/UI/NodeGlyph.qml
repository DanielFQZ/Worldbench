import QtQuick
import QtQuick.Shapes
import "NodePaths.js" as Paths

Shape {
    id: icon
    required property string kind
    required property color ink
    implicitWidth: 20
    implicitHeight: 20
    readonly property string outline: Paths.icons[kind] || ""
    transform: Scale {xScale:icon.width/24; yScale:icon.height/24}
    ShapePath {
        strokeColor: icon.ink
        strokeWidth: 1.8
        capStyle: ShapePath.RoundCap
        joinStyle: ShapePath.RoundJoin
        fillColor: "transparent"
        PathSvg {path:icon.outline}
    }
}
