import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

Flickable {
    id: page
    property QtObject light
    signal forgetRequested(QtObject light)
    readonly property var edges: ["left", "right", "top", "bottom", "all"]
    contentHeight: col.implicitHeight + 48
    clip: true
    ScrollBar.vertical: ScrollBar {}

    ColorDialog {
        id: colorDialog
        title: qsTr("Light colour")
        onAccepted: page.light.color = selectedColor
    }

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
                           !page.light.online ? (page.light.needsPassword === true ? qsTr("needs a password") : qsTr("not responding"))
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

        // Shelly devices with a password
        RowLayout {
            visible: page.light.needsPassword === true || page.light.hasPassword === true
            Layout.fillWidth: true
            spacing: 12
            Label { text: qsTr("Password"); Layout.preferredWidth: 96 }
            TextField {
                id: devicePassword
                Layout.preferredWidth: 280
                echoMode: TextInput.Password
                placeholderText: page.light.hasPassword === true ? qsTr("Saved (type a new one to replace it)") : qsTr("Password of this Shelly")
                onAccepted: if (text !== "") { page.light.setPassword(text); text = "" }
            }
            Button {
                text: qsTr("Save")
                enabled: devicePassword.text !== ""
                onClicked: { page.light.setPassword(devicePassword.text); devicePassword.text = "" }
            }
            Button {
                text: qsTr("Forget password")
                visible: page.light.hasPassword === true
                onClicked: page.light.setPassword("")
            }
            Item { Layout.fillWidth: true }
        }

        Label {
            visible: page.light.busy
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            opacity: 0.8
            text: qsTr("Screen sync is using this light. Stop screen sync to set its colour by hand.")
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 14
            enabled: page.light.online && !page.light.busy

            LabeledSlider {
                visible: page.light.canDim
                Layout.fillWidth: true
                label: qsTr("Brightness")
                from: 1; to: 100
                value: page.light.brightness
                valueText: Math.round(value) + " %"
                onMoved: v => page.light.brightness = Math.round(v)
            }

            RowLayout {
                visible: page.light.canColor
                Layout.fillWidth: true
                spacing: 12
                Label { text: qsTr("Colour"); Layout.preferredWidth: 96 }
                Repeater {
                    model: ["#ff0000", "#ff7a00", "#ffd000", "#00d060", "#00c8ff", "#0050ff", "#8a2be2", "#ff3ea5", "#ffffff"]
                    Rectangle {
                        required property string modelData
                        width: 28; height: 28; radius: 14
                        color: modelData
                        border.width: Qt.colorEqual(page.light.color, modelData) && page.light.colorTemp === 0 ? 3 : 1
                        border.color: border.width > 1 ? page.palette.highlight : page.palette.mid
                        TapHandler { onTapped: page.light.color = parent.modelData }
                    }
                }
                Button {
                    text: qsTr("Custom…")
                    icon.name: "color-picker"
                    onClicked: { colorDialog.selectedColor = page.light.color; colorDialog.open() }
                }
                Item { Layout.fillWidth: true }
            }

            LabeledSlider {
                visible: page.light.canTemp
                Layout.fillWidth: true
                label: qsTr("White")
                from: page.light.minKelvin; to: page.light.maxKelvin; stepSize: 100
                value: page.light.colorTemp > 0 ? page.light.colorTemp : Math.round((page.light.minKelvin + page.light.maxKelvin) / 200) * 100
                valueText: page.light.colorTemp > 0 ? Math.round(value) + " K" : qsTr("off")
                onMoved: v => page.light.colorTemp = Math.round(v)
            }

            // scenes and effects stored in the light, its bridge or its cloud account
            RowLayout {
                id: sceneRow
                visible: page.light.canScenes
                Layout.fillWidth: true
                spacing: 12
                property string started: ""
                readonly property var categories: {
                    const c = []
                    for (const s of page.light.sceneList) if (!c.includes(s.category)) c.push(s.category)
                    return c
                }
                readonly property var shown: page.light.sceneList.filter(s =>
                    (categories.length < 2 || s.category === sceneCategory.currentText)
                    && (sceneFind.text === "" || s.name.toLowerCase().includes(sceneFind.text.toLowerCase())))
                Connections {
                    target: page
                    function onLightChanged() { sceneRow.started = ""; sceneFind.text = "" }
                }
                Label { text: qsTr("Scene"); Layout.preferredWidth: 96 }
                ComboBox {
                    id: sceneCategory
                    visible: sceneRow.categories.length > 1
                    Layout.preferredWidth: 170
                    model: sceneRow.categories
                }
                TextField {
                    id: sceneFind
                    visible: page.light.sceneList.length > 12
                    Layout.preferredWidth: 160
                    placeholderText: qsTr("Find a scene")
                }
                ComboBox {
                    Layout.preferredWidth: 260
                    model: sceneRow.shown
                    textRole: "name"
                    displayText: sceneRow.started !== "" ? sceneRow.started
                                 : count > 0 ? qsTr("Choose a scene…") : qsTr("No scene matches")
                    enabled: count > 0
                    onActivated: i => {
                        sceneRow.started = sceneRow.shown[i].name
                        page.light.applyScene(sceneRow.shown[i].id)
                    }
                }
                Item { Layout.fillWidth: true }
            }
            Hint {
                visible: page.light.canScenes && (page.light.brand === "hue" || page.light.brand.startsWith("lifx"))
                text: page.light.brand === "hue" ? qsTr("A Hue scene sets every light in its room or zone.")
                                                 : qsTr("A LIFX scene sets every light it includes.")
            }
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
