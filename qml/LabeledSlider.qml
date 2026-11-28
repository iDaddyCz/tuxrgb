import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

RowLayout {
    id: root
    property string label
    property real from: 0
    property real to: 100
    property real stepSize: 1
    property real value: 0
    property string valueText: Math.round(value)
    signal moved(real value)
    spacing: 12

    Label { text: root.label; Layout.preferredWidth: 96 }
    Slider {
        id: slider
        Layout.fillWidth: true
        from: root.from; to: root.to
        // no stepSize on the control itself: the desktop style would draw a tick per step
        onMoved: root.moved(root.stepSize > 0 ? Math.round(value / root.stepSize) * root.stepSize : value)
        Binding on value { value: root.value; when: !slider.pressed }
    }
    Label { text: root.valueText; Layout.preferredWidth: 64; horizontalAlignment: Text.AlignRight }
}
