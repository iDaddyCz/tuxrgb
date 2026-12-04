import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import TuxRGB

Flickable {
    id: page
    property bool active: true
    readonly property QtObject sync: app.sync
    contentHeight: col.implicitHeight + 48
    clip: true
    ScrollBar.vertical: ScrollBar {}

    Binding { target: app.sync; property: "previewEnabled"; value: page.active }
    Component.onDestruction: app.sync.previewEnabled = false

    function slots(edge) {
        let n = 0
        for (const s of sync.strips) if (s.edge === edge) n = Math.max(n, s.slot + 1)
        return n
    }

    ColumnLayout {
        id: col
        x: 28; y: 24
        width: page.width - 56
        spacing: 16

        RowLayout {
            Layout.fillWidth: true
            ColumnLayout {
                spacing: 2
                Label { text: qsTr("Screen sync"); font.pixelSize: 20 }
                Label {
                    opacity: 0.7
                    text: page.sync.state === "running"
                          ? qsTr("Running  ·  %1 × %2 at %3 fps  ·  %4 lights").arg(page.sync.sourceSize.width).arg(page.sync.sourceSize.height).arg(page.sync.captureFps).arg(page.sync.lightCount)
                          : page.sync.state === "starting" ? qsTr("Waiting for the screen share…")
                          : qsTr("Off  ·  the lights follow the edges of your screen while this runs")
                }
            }
            Item { Layout.fillWidth: true }
            Button {
                text: page.sync.active ? qsTr("Stop sync") : qsTr("Start sync")
                icon.name: page.sync.active ? "media-playback-stop" : "media-playback-start"
                highlighted: true
                onClicked: page.sync.toggle()
            }
        }

        Label {
            visible: page.sync.state === "error"
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: "#d85a30"
            text: page.sync.error
        }

        Item {
            id: stage
            readonly property int pitch: 16
            readonly property real padL: page.slots("left") * pitch + 6
            readonly property real padR: page.slots("right") * pitch + 6
            readonly property real padT: page.slots("top") * pitch + 6
            readonly property real padB: page.slots("bottom") * pitch + 6
            readonly property real aspect: page.sync.sourceSize.width > 0
                                           ? page.sync.sourceSize.width / page.sync.sourceSize.height
                                           : Screen.width / Screen.height
            readonly property real screenW: Math.min(width - padL - padR, 250 * aspect)
            readonly property real screenH: screenW / aspect
            Layout.fillWidth: true
            Layout.preferredHeight: screenH + padT + padB

            Rectangle {
                id: screen
                x: stage.padL + (stage.width - stage.padL - stage.padR - width) / 2
                y: stage.padT
                width: stage.screenW; height: stage.screenH
                color: Qt.tint(page.palette.window, Qt.rgba(0, 0, 0, 0.25))
                border.color: page.palette.mid
                radius: 4
                clip: true

                ScreenPreview { anchors.fill: parent; anchors.margins: 1; engine: app.sync }
                Label {
                    anchors.centerIn: parent
                    visible: page.sync.state !== "running"
                    opacity: 0.7
                    text: qsTr("Start sync to see the live picture")
                }
                Repeater {
                    model: page.sync.usedEdges
                    Rectangle {
                        required property string modelData
                        readonly property bool vertical: modelData === "left" || modelData === "right"
                        width: vertical ? screen.width * page.sync.depth : screen.width
                        height: vertical ? screen.height : screen.height * page.sync.depth
                        x: modelData === "right" ? screen.width - width : 0
                        y: modelData === "bottom" ? screen.height - height : 0
                        color: Qt.rgba(page.palette.highlight.r, page.palette.highlight.g, page.palette.highlight.b, 0.18)
                        border.color: page.palette.highlight
                    }
                }
            }

            Repeater {
                model: page.sync.strips
                Grid {
                    id: strip
                    required property var modelData
                    readonly property bool vertical: modelData.edge === "left" || modelData.edge === "right"
                    readonly property int n: modelData.colors.length
                    spacing: 2
                    columns: vertical ? 1 : n
                    x: modelData.edge === "left" ? screen.x - (modelData.slot + 1) * stage.pitch
                       : modelData.edge === "right" ? screen.x + screen.width + 4 + modelData.slot * stage.pitch
                       : modelData.whole ? screen.x + (screen.width - width) / 2 : screen.x
                    y: modelData.edge === "top" ? screen.y - (modelData.slot + 1) * stage.pitch
                       : modelData.edge === "bottom" ? screen.y + screen.height + 4 + modelData.slot * stage.pitch : screen.y
                    width: vertical ? 12 : modelData.whole ? Math.min(screen.width, n * 26) : screen.width
                    height: vertical ? screen.height : 12
                    Repeater {
                        model: strip.modelData.colors
                        Rectangle {
                            required property string modelData
                            width: strip.vertical ? 12 : (strip.width - (strip.n - 1) * 2) / strip.n
                            height: strip.vertical ? (strip.height - (strip.n - 1) * 2) / strip.n : 12
                            radius: strip.modelData.whole ? 6 : 2
                            color: modelData !== "" ? modelData : Qt.rgba(page.palette.text.r, page.palette.text.g, page.palette.text.b, 0.22)
                        }
                    }
                }
            }
        }

        Label {
            visible: page.sync.strips.length === 0
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            opacity: 0.8
            text: app.devices.count === 0
                  ? qsTr("No lights found yet. Open Settings to check why.")
                  : qsTr("No light is set to follow the screen. Open a light and tick “Use this light for screen sync”.")
        }

        // screen sync profiles: the sliders below always change the one chosen here
        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            Label { text: qsTr("Profile"); Layout.preferredWidth: 96 }
            ComboBox {
                Layout.preferredWidth: 180
                model: page.sync.profiles.list
                textRole: "name"
                currentIndex: page.sync.profiles.list.findIndex(p => p.active)
                onActivated: i => page.sync.profiles.activate(model[i].id)
            }
            ToolButton {
                icon.name: "document-edit"
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Name, apps that start it, and lights")
                onClicked: profileDialog.openFor(page.sync.profiles.active)
            }
            ToolButton {
                icon.name: "list-add"
                ToolTip.visible: hovered
                ToolTip.text: qsTr("New profile, starting as a copy of this one")
                onClicked: {
                    const id = page.sync.profiles.create(qsTr("New profile"))
                    page.sync.profiles.activate(id)
                    profileDialog.openFor(id)
                }
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                opacity: 0.7
                text: page.sync.profiles.ruleNote !== "" ? page.sync.profiles.ruleNote : qsTr("The sliders below change this profile.")
            }
        }
        SyncProfileDialog { id: profileDialog }

        GridLayout {
            Layout.fillWidth: true
            columns: width > 620 ? 2 : 1
            columnSpacing: 32
            rowSpacing: 12
            LabeledSlider {
                Layout.fillWidth: true
                label: qsTr("Brightness"); from: 1; to: 100
                value: page.sync.brightness
                valueText: Math.round(value) + " %"
                onMoved: v => page.sync.brightness = Math.round(v)
            }
            LabeledSlider {
                Layout.fillWidth: true
                label: qsTr("Saturation"); from: 0.5; to: 2.5; stepSize: 0.05
                value: page.sync.saturation
                valueText: Math.round(value * 100) + " %"
                onMoved: v => page.sync.saturation = v
            }
            LabeledSlider {
                Layout.fillWidth: true
                label: qsTr("Smoothing"); from: 0; to: 0.95; stepSize: 0.05
                value: page.sync.smoothing
                valueText: Math.round(value * 100) + " %"
                onMoved: v => page.sync.smoothing = v
            }
            LabeledSlider {
                Layout.fillWidth: true
                label: qsTr("Edge depth"); from: 0.02; to: 0.5; stepSize: 0.01
                value: page.sync.depth
                valueText: Math.round(value * 100) + " %"
                onMoved: v => page.sync.depth = v
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            Button {
                text: qsTr("Choose a different screen")
                onClicked: {
                    const wasActive = page.sync.active
                    page.sync.stop()
                    page.sync.forgetScreen()
                    if (wasActive) page.sync.start()
                }
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                opacity: 0.7
                text: qsTr("The first start asks which screen to share. Your choice is remembered.")
            }
        }
    }
}
