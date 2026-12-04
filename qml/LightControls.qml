import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

// Brightness, colour and white for a light or a group (both have the same property names).
ColumnLayout {
    id: root
    property QtObject target
    spacing: 14

    ColorDialog {
        id: colorDialog
        title: qsTr("Light colour")
        onAccepted: root.target.color = selectedColor
    }

    LabeledSlider {
        visible: root.target.canDim
        Layout.fillWidth: true
        label: qsTr("Brightness")
        from: 1; to: 100
        value: root.target.brightness
        valueText: Math.round(value) + " %"
        onMoved: v => root.target.brightness = Math.round(v)
    }

    RowLayout {
        visible: root.target.canColor
        Layout.fillWidth: true
        spacing: 12
        Label { text: qsTr("Colour"); Layout.preferredWidth: 96 }
        Repeater {
            model: ["#ff0000", "#ff7a00", "#ffd000", "#00d060", "#00c8ff", "#0050ff", "#8a2be2", "#ff3ea5", "#ffffff"]
            Rectangle {
                required property string modelData
                width: 28; height: 28; radius: 14
                color: modelData
                border.width: Qt.colorEqual(root.target.color, modelData) && root.target.colorTemp === 0 ? 3 : 1
                border.color: border.width > 1 ? root.palette.highlight : root.palette.mid
                TapHandler { onTapped: root.target.color = parent.modelData }
            }
        }
        Button {
            text: qsTr("Custom…")
            icon.name: "color-picker"
            onClicked: { colorDialog.selectedColor = root.target.color; colorDialog.open() }
        }
        Item { Layout.fillWidth: true }
    }

    LabeledSlider {
        visible: root.target.canTemp
        Layout.fillWidth: true
        label: qsTr("White")
        from: root.target.minKelvin; to: root.target.maxKelvin; stepSize: 100
        value: root.target.colorTemp > 0 ? root.target.colorTemp : Math.round((root.target.minKelvin + root.target.maxKelvin) / 200) * 100
        valueText: root.target.colorTemp > 0 ? Math.round(value) + " K" : qsTr("off")
        onMoved: v => root.target.colorTemp = Math.round(v)
    }
}
