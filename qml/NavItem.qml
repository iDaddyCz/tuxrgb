import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ItemDelegate {
    id: root
    property bool selected: false
    property color dot: "transparent"
    Layout.fillWidth: true
    highlighted: selected
    Rectangle {
        visible: root.dot.a > 0
        width: 8; height: 8; radius: 4
        color: root.dot
        anchors.right: parent.right
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
    }
}
