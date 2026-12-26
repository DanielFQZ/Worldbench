import QtQuick
import QtQuick.Controls
import "Theme.js" as Theme

ProgressBar {
    id: bar
    padding: 0
    background: Rectangle { implicitHeight: 8; implicitWidth: 180; radius: 4; color: Theme.progressTrack }
    contentItem: Item {
        Rectangle {
            height: parent.height
            width: parent.width * bar.visualPosition
            radius: 4
            color: Theme.progressFill
        }
    }
}
