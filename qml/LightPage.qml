import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Flickable {
    id: page
    property QtObject light
    signal forgetRequested(QtObject light)
    readonly property var edges: ["left", "right", "top", "bottom", "all"]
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
                    text: page.light.name
                    font.pixelSize: 20
                    onEditingFinished: page.light.name = text
                }
                Label {
                    opacity: 0.7
                    text: [page.light.brandTitle, page.light.model, page.light.address,
                           page.light.nameSource !== "" ? qsTr("name from %1").arg(page.light.nameSource) : "",
                           !page.light.online ? qsTr("not responding")
                           : page.light.busy ? qsTr("busy (screen sync or test)") : qsTr("connected")]
                          .filter(t => t !== "").join("  ·  ")
                }
            }
            Item { Layout.fillWidth: true }
            Switch {
                text: checked ? qsTr("On") : qsTr("Off")
                checked: page.light.on
                enabled: page.light.online && !page.light.busy
                onToggled: page.light.on = checked
            }
        }

        Label {
            visible: page.light.note !== ""
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            opacity: 0.8
            text: page.light.note
        }

        Label {
            visible: page.light.busy
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            opacity: 0.8
            text: qsTr("Screen sync is using this light. Stop screen sync to set its colour by hand.")
        }

        LightControls {
            Layout.fillWidth: true
            target: page.light
            enabled: page.light.online && !page.light.busy
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: page.palette.mid; opacity: 0.4; Layout.topMargin: 6 }

        ColumnLayout {
            visible: page.light.canSync
            Layout.fillWidth: true
            spacing: 14

            Label { text: qsTr("Placement"); font.bold: true }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                opacity: 0.8
                text: qsTr("Tell TuxRGB where each part of this light sits around the screen. The test pattern lights left parts red, right green, top blue, bottom amber and whole-screen purple for 8 seconds, with a white end that should point up (or to the left). Wrong colour: change the place. White at the wrong end: flip it. A single bulb or lamp usually takes the whole screen.")
            }
            Repeater {
                model: page.light.bars
                RowLayout {
                    id: barRow
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    spacing: 12
                    Label { text: qsTr("Part %1").arg(barRow.index + 1); Layout.preferredWidth: 96 }
                    ComboBox {
                        Layout.preferredWidth: 170
                        model: [qsTr("Left edge"), qsTr("Right edge"), qsTr("Top edge"), qsTr("Bottom edge"), qsTr("Whole screen")]
                        currentIndex: Math.max(0, page.edges.indexOf(barRow.modelData.edge))
                        onActivated: i => page.light.setBar(barRow.index, page.edges[i], barRow.modelData.reversed)
                    }
                    CheckBox {
                        text: qsTr("Flip")
                        visible: barRow.modelData.count > 1
                        checked: barRow.modelData.reversed
                        onToggled: page.light.setBar(barRow.index, barRow.modelData.edge, checked)
                    }
                    SpinBox {
                        visible: page.light.editableBars
                        from: 1; to: 1000
                        editable: true
                        value: barRow.modelData.count
                        onValueModified: page.light.setBarCount(barRow.index, value)
                    }
                    Label {
                        text: page.light.editableBars ? qsTr("LEDs") : qsTr("%1 segments").arg(barRow.modelData.count)
                        opacity: 0.6
                    }
                    ToolButton {
                        visible: page.light.editableBars && page.light.bars.length > 1
                        icon.name: "list-remove"
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Remove this part")
                        onClicked: page.light.removeBar(barRow.index)
                    }
                    Item { Layout.fillWidth: true }
                }
            }
            RowLayout {
                visible: page.light.editableBars
                spacing: 12
                Button { text: qsTr("Add a part"); icon.name: "list-add"; onClicked: page.light.addBar() }
                Label {
                    opacity: 0.7
                    visible: page.light.ledCount > 0
                    text: qsTr("The strip reports %1 LEDs.").arg(page.light.ledCount)
                }
            }
            CheckBox {
                text: qsTr("Use this light for screen sync")
                checked: page.light.inSync
                onToggled: page.light.inSync = checked
            }
        }

        RowLayout {
            spacing: 12
            Button {
                text: page.light.canSync ? qsTr("Show test pattern") : qsTr("Blink to identify")
                enabled: page.light.online && !page.light.busy
                onClicked: app.sync.identify(page.light)
            }
            Item { Layout.fillWidth: true }
            Button {
                text: qsTr("Forget this light")
                icon.name: "edit-delete"
                onClicked: forgetDialog.open()
            }
        }
    }

    Dialog {
        id: forgetDialog
        anchors.centerIn: parent
        modal: true
        title: qsTr("Forget %1?").arg(page.light ? page.light.name : "")
        standardButtons: Dialog.Ok | Dialog.Cancel
        Label {
            width: 380
            wrapMode: Text.WordWrap
            text: qsTr("TuxRGB will stop showing this light and ignore it in future searches. Adding it again by its address brings it back.")
        }
        onAccepted: page.forgetRequested(page.light)
    }
}
