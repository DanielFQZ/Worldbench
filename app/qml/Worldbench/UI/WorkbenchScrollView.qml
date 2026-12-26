import QtQuick
import QtQuick.Controls

ScrollView {
    id: view
    rightPadding: padding + track.implicitWidth
    ScrollBar.vertical: WorkbenchScrollBar {
        id: track
        objectName: "verticalTrack"
        parent: view
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        z: 2
    }
}
