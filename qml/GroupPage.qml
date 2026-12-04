import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Flickable {
    id: page
    property QtObject group
    signal deleteRequested(QtObject group)
    contentHeight: col.implicitHeight + 48
    clip: true
    ScrollBar.vertical: ScrollBar {}

    ColumnLayout {
        id: col
        x: 28; y: 24
        width: page.width - 56
        spacing: 14

        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            ColumnLayout {
                spacing: 2
                TextField {
                    Layout.preferredWidth: 360
                    text: page.group.name
                    placeholderText: qsTr("Group name")
                    font.pixelSize: 20
                    onEditingFinished: page.group.name = text
                }
                Label {
                    opacity: 0.7
                    text: page.group.lightCount === 0 ? qsTr("No lights yet: tick them below")
                          : [page.group.lightCount === 1 ? qsTr("1 light") : qsTr("%1 lights").arg(page.group.lightCount),
                             !page.group.online ? qsTr("not responding")
                             : page.group.busy ? qsTr("busy (screen sync or test)") : ""].filter(t => t !== "").join("  ·  ")
                }
            }
            Item { Layout.fillWidth: true }
            Switch {
                text: checked ? qsTr("On") : qsTr("Off")
                checked: page.group.on
                enabled: page.group.online && !page.group.busy
                onToggled: page.group.on = checked
            }
        }

        Label {
            visible: page.group.busy
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            opacity: 0.8
            text: qsTr("Screen sync is using every light in this group. Stop screen sync to set their colour by hand.")
        }

        LightControls {
            Layout.fillWidth: true
            target: page.group
            enabled: page.group.online && !page.group.busy
        }

        Hint {
            visible: page.group.lightCount > 1
            text: qsTr("Each light takes what it can: plugs only switch on and off, and lights without colour keep their white. Lights that are following the screen are left alone.")
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: page.palette.mid; opacity: 0.4; Layout.topMargin: 6 }

        Label { text: qsTr("Lights in this group"); font.bold: true }
        Hint { text: qsTr("A light can be in more than one group.") }
        Repeater {
            model: app.devices
            CheckBox {
                required property QtObject device
                text: device.name + (device.online ? "" : "  ·  " + qsTr("not responding"))
                checked: page.group.members.indexOf(device.id) >= 0
                onToggled: page.group.setMember(device.id, checked)
            }
        }

        RowLayout {
            spacing: 12
            Item { Layout.fillWidth: true }
            Button {
                text: qsTr("Delete this group")
                icon.name: "edit-delete"
                onClicked: deleteDialog.open()
            }
        }
    }

    Dialog {
        id: deleteDialog
        anchors.centerIn: parent
        modal: true
        title: qsTr("Delete %1?").arg(page.group ? page.group.name : "")
        standardButtons: Dialog.Ok | Dialog.Cancel
        Label {
            width: 380
            wrapMode: Text.WordWrap
            text: qsTr("Only the group goes away. Its lights stay as they are.")
        }
        onAccepted: page.deleteRequested(page.group)
    }
}
