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
                    text: page.sync.state === "running" && page.sync.source === "music"
                          ? qsTr("Running  ·  following the music  ·  %1 lights").arg(page.sync.lightCount)
                          : page.sync.state === "running"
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

        MusicControls { Layout.fillWidth: true; sync: page.sync }

        ZoneEditor { Layout.fillWidth: true; sync: page.sync }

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
                visible: page.sync.source !== "music"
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
                visible: page.sync.source !== "music"
                Layout.fillWidth: true
                label: qsTr("Edge depth"); from: 0.02; to: 0.5; stepSize: 0.01
                value: page.sync.depth
                valueText: Math.round(value * 100) + " %"
                onMoved: v => page.sync.depth = v
            }
        }

        RowLayout {
            visible: page.sync.source !== "music"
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
