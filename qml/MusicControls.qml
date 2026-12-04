import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// What the lights follow (screen, music or both) and how they react to the music.
ColumnLayout {
    id: root
    property QtObject sync: app.sync
    readonly property var modes: ["spectrum", "pulse", "glow"]
    spacing: 10

    RowLayout {
        spacing: 8
        Label { text: qsTr("Follow"); Layout.preferredWidth: 96 }
        Repeater {
            model: [{key: "screen", text: qsTr("Screen"), icon: "video-display"},
                    {key: "music", text: qsTr("Music"), icon: "audio-volume-high"},
                    {key: "both", text: qsTr("Screen + music"), icon: "media-playlist-play"}]
            Button {
                required property var modelData
                text: modelData.text
                icon.name: modelData.icon
                checkable: true
                checked: root.sync.source === modelData.key
                onClicked: {
                    root.sync.source = modelData.key
                    checked = Qt.binding(() => root.sync.source === modelData.key)   // clicking broke the binding
                }
            }
        }
        Item { Layout.fillWidth: true }
    }

    RowLayout {
        visible: root.sync.source === "music"
        Layout.fillWidth: true
        spacing: 12
        Label { text: qsTr("Effect"); Layout.preferredWidth: 96 }
        ComboBox {
            Layout.preferredWidth: 170
            model: [qsTr("Spectrum"), qsTr("Pulse"), qsTr("Glow")]
            currentIndex: Math.max(0, root.modes.indexOf(root.sync.musicMode))
            onActivated: i => root.sync.musicMode = root.modes[i]
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            opacity: 0.7
            text: root.sync.musicMode === "pulse" ? qsTr("A new colour on every beat, fading in between.")
                  : root.sync.musicMode === "glow" ? qsTr("One slowly changing colour that gets brighter when the music is louder.")
                  : qsTr("Each light runs from bass (red, at the bottom or left) to treble (violet).")
        }
    }

    LabeledSlider {
        visible: root.sync.source !== "screen"
        Layout.fillWidth: true
        label: qsTr("Sensitivity"); from: 0.25; to: 3; stepSize: 0.05
        value: root.sync.sensitivity
        valueText: Math.round(value * 100) + " %"
        onMoved: v => root.sync.sensitivity = v
    }

    Hint {
        visible: root.sync.source !== "screen"
        text: root.sync.source === "music"
              ? qsTr("The lights follow whatever the computer plays; no screen is shared. When it goes quiet they glow softly until the music comes back.")
              : qsTr("The lights show the screen, and their brightness follows the music and flashes on the beat.")
    }
}
