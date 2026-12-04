import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import TuxRGB

// The screen with every light part drawn as a strip beside its edge. A strip can be dragged
// along its edge, shortened from its ends, or dragged to another edge. The light is only told
// when the mouse is let go, so dragging stays smooth while the preview keeps updating.
ColumnLayout {
    id: editor
    property QtObject sync: app.sync
    readonly property var strips: sync.strips
    readonly property var edges: ["left", "right", "top", "bottom", "all"]
    readonly property var blank: ({edge: "left", whole: false, slot: 0, start: 0, end: 1, depth: 0, colors: [],
                                   reversed: false, count: 1, parts: 1, bar: 0, name: "", device: null})
    readonly property real minLength: 0.06
    property int selected: -1
    readonly property var current: selected >= 0 && selected < strips.length ? strips[selected] : null

    // the strip being dragged: what was grabbed, and where it would go now
    property int dragIndex: -1
    property string dragMode
    property string dragEdge
    property real dragStart
    property real dragEnd
    property real origStart
    property real origEnd
    property point pressAt
    property bool moved: false
    spacing: 10

    function lanes(edge) {
        let n = 0
        for (const s of strips) if (s.edge === edge) n = Math.max(n, s.slot + 1)
        return n
    }
    // position along an edge: 0 = top or left end of the screen
    function along(edge, p) {
        return edge === "left" || edge === "right" ? (p.y - screen.y) / screen.height : (p.x - screen.x) / screen.width
    }
    function snap(v) {
        if (v < 0.02) return 0
        if (v > 0.98) return 1
        if (Math.abs(v - 0.5) < 0.015) return 0.5
        return Math.round(v * 200) / 200
    }
    // The edge under the pointer. The current edge is kept until the pointer is clearly away
    // from it, so moving along an edge past a corner doesn't jump to the next one.
    function edgeAt(p, current) {
        const out = {left: screen.x - p.x, right: p.x - screen.x - screen.width,
                     top: screen.y - p.y, bottom: p.y - screen.y - screen.height}
        let best = current, value = -Infinity
        for (const e of ["left", "right", "top", "bottom"]) if (out[e] > value) { best = e; value = out[e] }
        if (value <= 0) {   // inside the screen: the nearest edge
            const inside = {left: -out.left / screen.width, right: -out.right / screen.width,
                            top: -out.top / screen.height, bottom: -out.bottom / screen.height}
            value = Infinity
            for (const e of ["left", "right", "top", "bottom"]) if (inside[e] < value) { best = e; value = inside[e] }
        }
        return best !== current && Math.abs(out[current]) < 28 ? current : best
    }

    function press(index, mode, p) {
        selected = index
        const s = strips[index]
        if (s.whole) return
        dragIndex = index
        dragMode = mode
        dragEdge = s.edge
        dragStart = origStart = s.start
        dragEnd = origEnd = s.end
        pressAt = p
        moved = false
    }
    function drag(p) {
        if (dragIndex < 0) return
        if (!moved && Math.abs(p.x - pressAt.x) + Math.abs(p.y - pressAt.y) < 4) return
        moved = true
        const s = strips[dragIndex]
        if (dragMode === "move") {
            const edge = edgeAt(p, dragEdge)
            const len = origEnd - origStart
            let start = edge === s.edge ? origStart + along(edge, p) - along(edge, pressAt) : along(edge, p) - len / 2
            start = Math.max(0, Math.min(1 - len, start))
            if (start < 0.02) start = 0
            else if (start > 0.98 - len) start = 1 - len
            dragEdge = edge
            dragStart = start
            dragEnd = start + len
        } else if (dragMode === "start") {
            dragStart = Math.max(0, Math.min(dragEnd - minLength, snap(along(dragEdge, p))))
        } else {
            dragEnd = Math.min(1, Math.max(dragStart + minLength, snap(along(dragEdge, p))))
        }
    }
    function release() {
        if (dragIndex >= 0 && moved) {
            const s = strips[dragIndex]
            s.device.setBarZone(s.bar, dragEdge, dragStart, dragEnd, s.reversed)
        }
        dragIndex = -1
    }

    Item {
        id: stage
        readonly property int pitch: 16
        readonly property real padL: editor.lanes("left") * pitch + 6
        readonly property real padR: editor.lanes("right") * pitch + 6
        readonly property real padT: editor.lanes("top") * pitch + 6
        readonly property real padB: editor.lanes("bottom") * pitch + 6
        readonly property real aspect: editor.sync.sourceSize.width > 0
                                       ? editor.sync.sourceSize.width / editor.sync.sourceSize.height
                                       : Screen.width / Screen.height
        readonly property real screenW: Math.min(width - padL - padR, 250 * aspect)
        readonly property real screenH: screenW / aspect
        Layout.fillWidth: true
        Layout.preferredHeight: screenH + padT + padB

        MouseArea { anchors.fill: parent; onClicked: editor.selected = -1 }

        Rectangle {
            id: screen
            x: stage.padL + (stage.width - stage.padL - stage.padR - width) / 2
            y: stage.padT
            width: stage.screenW; height: stage.screenH
            color: Qt.tint(editor.palette.window, Qt.rgba(0, 0, 0, 0.25))
            border.color: editor.palette.mid
            radius: 4
            clip: true

            ScreenPreview { anchors.fill: parent; anchors.margins: 1; engine: editor.sync }
            Label {
                anchors.centerIn: parent
                visible: editor.sync.state !== "running" || (editor.sync.source === "music" && editor.sync.music.silent === true)
                opacity: 0.7
                text: editor.sync.state !== "running"
                      ? (editor.sync.source === "music" ? qsTr("Start sync to let the lights follow the music")
                                                        : qsTr("Start sync to see the live picture"))
                      : qsTr("Waiting for sound…")
            }

            // the stretch of screen each part takes its colour from
            Repeater {
                model: editor.sync.source === "music" ? 0 : editor.strips.length
                Rectangle {
                    required property int index
                    readonly property var s: editor.strips[index] ?? editor.blank
                    readonly property bool dragging: editor.dragIndex === index
                    readonly property string edge: dragging ? editor.dragEdge : s.edge
                    readonly property real zs: dragging ? editor.dragStart : s.start
                    readonly property real ze: dragging ? editor.dragEnd : s.end
                    readonly property real depth: s.depth > 0 ? s.depth : editor.sync.depth
                    readonly property bool vertical: edge === "left" || edge === "right"
                    readonly property bool lit: dragging || editor.selected === index
                    visible: !s.whole
                    x: vertical ? (edge === "right" ? screen.width * (1 - depth) : 0) : zs * screen.width
                    y: vertical ? zs * screen.height : (edge === "bottom" ? screen.height * (1 - depth) : 0)
                    width: vertical ? screen.width * depth : (ze - zs) * screen.width
                    height: vertical ? (ze - zs) * screen.height : screen.height * depth
                    color: Qt.rgba(editor.palette.highlight.r, editor.palette.highlight.g, editor.palette.highlight.b, lit ? 0.32 : 0.14)
                    border.color: Qt.rgba(editor.palette.highlight.r, editor.palette.highlight.g, editor.palette.highlight.b, lit ? 1 : 0.6)
                }
            }

            // what the music sounds like, bass on the left
            Row {
                readonly property var bands: editor.sync.music.bands ?? []
                visible: editor.sync.state === "running" && editor.sync.source !== "screen" && bands.length > 0
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 8
                height: parent.height * (editor.sync.source === "music" ? 0.55 : 0.2)
                spacing: 3
                Repeater {
                    model: parent.bands.length
                    Rectangle {
                        required property int index
                        anchors.bottom: parent.bottom
                        width: Math.max(3, screen.width * 0.5 / 16 - 3)
                        height: Math.max(2, parent.height * (parent.bands[index] ?? 0))
                        radius: 2
                        color: Qt.hsva(0.78 * index / 15, 0.85, 0.95, 0.85)
                    }
                }
            }
        }

        Repeater {
            model: editor.strips.length
            Item {
                id: strip
                required property int index
                readonly property var s: editor.strips[index] ?? editor.blank
                readonly property bool dragging: editor.dragIndex === index
                readonly property string edge: dragging ? editor.dragEdge : s.edge
                readonly property real zs: dragging ? editor.dragStart : s.start
                readonly property real ze: dragging ? editor.dragEnd : s.end
                readonly property int slot: dragging && editor.dragEdge !== s.edge ? editor.lanes(editor.dragEdge) : s.slot
                readonly property bool vertical: edge === "left" || edge === "right"
                readonly property int n: s.colors.length
                readonly property real gap: (vertical ? height : width) / Math.max(1, n) > 6 ? 2 : 0
                z: dragging ? 2 : 1
                x: s.whole ? screen.x + (screen.width - width) / 2
                   : edge === "left" ? screen.x - (slot + 1) * stage.pitch
                   : edge === "right" ? screen.x + screen.width + 4 + slot * stage.pitch
                   : screen.x + zs * screen.width
                y: s.whole ? screen.y + screen.height + 4 + slot * stage.pitch
                   : edge === "top" ? screen.y - (slot + 1) * stage.pitch
                   : edge === "bottom" ? screen.y + screen.height + 4 + slot * stage.pitch
                   : screen.y + zs * screen.height
                width: vertical ? 12 : s.whole ? Math.min(screen.width, n * 26) : (ze - zs) * screen.width
                height: vertical ? (ze - zs) * screen.height : 12

                Grid {
                    anchors.fill: parent
                    spacing: strip.gap
                    columns: strip.vertical ? 1 : Math.max(1, strip.n)
                    Repeater {
                        model: strip.s.colors
                        Rectangle {
                            required property string modelData
                            width: strip.vertical ? 12 : (strip.width - (strip.n - 1) * strip.gap) / strip.n
                            height: strip.vertical ? (strip.height - (strip.n - 1) * strip.gap) / strip.n : 12
                            radius: strip.s.whole ? 6 : 2
                            color: modelData !== "" ? modelData : Qt.rgba(editor.palette.text.r, editor.palette.text.g, editor.palette.text.b, 0.22)
                        }
                    }
                }
                // the end where the first LED sits
                Rectangle {
                    visible: !strip.s.whole && strip.s.count > 1
                    width: strip.vertical ? 6 : 4; height: strip.vertical ? 4 : 6
                    radius: 2
                    color: "white"
                    border.color: "#60000000"
                    x: strip.vertical ? 3 : (strip.s.reversed ? strip.width - width - 1 : 1)
                    y: strip.vertical ? (strip.s.reversed ? strip.height - height - 1 : 1) : 3
                }
                Rectangle {
                    visible: editor.selected === strip.index || strip.dragging
                    anchors.fill: parent
                    anchors.margins: -3
                    radius: 4
                    color: "transparent"
                    border.color: editor.palette.highlight
                    border.width: 2
                }

                MouseArea {
                    anchors.fill: parent
                    anchors.margins: -3
                    preventStealing: true   // the page scrolls otherwise
                    cursorShape: strip.s.whole ? Qt.PointingHandCursor : pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                    onPressed: m => editor.press(strip.index, "move", mapToItem(stage, m.x, m.y))
                    onPositionChanged: m => editor.drag(mapToItem(stage, m.x, m.y))
                    onReleased: editor.release()
                    onCanceled: editor.dragIndex = -1
                }
                // handles at both ends to shorten or lengthen the part
                Repeater {
                    model: strip.s.whole ? [] : ["start", "end"]
                    MouseArea {
                        required property string modelData
                        width: strip.vertical ? strip.width + 6 : 9
                        height: strip.vertical ? 9 : strip.height + 6
                        x: strip.vertical ? -3 : (modelData === "start" ? -5 : strip.width - 4)
                        y: strip.vertical ? (modelData === "start" ? -5 : strip.height - 4) : -3
                        preventStealing: true
                        cursorShape: strip.vertical ? Qt.SizeVerCursor : Qt.SizeHorCursor
                        onPressed: m => editor.press(strip.index, modelData, mapToItem(stage, m.x, m.y))
                        onPositionChanged: m => editor.drag(mapToItem(stage, m.x, m.y))
                        onReleased: editor.release()
                        onCanceled: editor.dragIndex = -1
                    }
                }
            }
        }
    }

    // the selected part
    RowLayout {
        visible: editor.current !== null
        Layout.fillWidth: true
        spacing: 12
        Label {
            font.bold: true
            text: !editor.current ? "" : editor.current.parts > 1
                  ? qsTr("%1, part %2").arg(editor.current.name).arg(editor.current.bar + 1) : editor.current.name
        }
        ComboBox {
            Layout.preferredWidth: 170
            model: [qsTr("Left edge"), qsTr("Right edge"), qsTr("Top edge"), qsTr("Bottom edge"), qsTr("Whole screen")]
            currentIndex: !editor.current ? 0 : editor.current.whole ? 4 : Math.max(0, editor.edges.indexOf(editor.current.edge))
            onActivated: i => {
                // a stretch of one edge means nothing on the whole screen, and the other way round
                const keep = editor.edges[i] !== "all" && !editor.current.whole
                editor.current.device.setBarZone(editor.current.bar, editor.edges[i], keep ? editor.current.start : 0,
                                                 keep ? editor.current.end : 1, editor.current.reversed)
            }
        }
        Button {
            text: qsTr("Flip")
            icon.name: "object-flip-vertical"
            visible: editor.current !== null && editor.current.count > 1
            onClicked: editor.current.device.setBarZone(editor.current.bar, editor.current.whole ? "all" : editor.current.edge,
                                                        editor.current.start, editor.current.end, !editor.current.reversed)
        }
        Button {
            text: qsTr("Whole edge")
            visible: editor.current !== null && !editor.current.whole && (editor.current.start > 0 || editor.current.end < 1)
            onClicked: editor.current.device.setBarZone(editor.current.bar, editor.current.edge, 0, 1, editor.current.reversed)
        }
        Button {
            text: qsTr("Show test pattern")
            enabled: editor.current !== null && editor.current.device.online && !editor.current.device.busy
            onClicked: editor.sync.identify(editor.current.device)
        }
        Item { Layout.fillWidth: true }
    }
    LabeledSlider {
        visible: editor.current !== null && !editor.current.whole && editor.sync.source !== "music"
        Layout.fillWidth: true
        label: qsTr("Part depth"); from: 0; to: 0.5; stepSize: 0.01
        value: editor.current ? editor.current.depth : 0
        valueText: value < 0.02 ? qsTr("as below") : Math.round(value * 100) + " %"
        onMoved: v => editor.current.device.setBarDepth(editor.current.bar, v)
    }

    RowLayout {
        visible: editor.strips.length > 0
        Layout.fillWidth: true
        spacing: 12
        Label { text: qsTr("Quick layout"); Layout.preferredWidth: 96 }
        Button { text: qsTr("Sides"); onClicked: editor.sync.applyZonePreset("sides") }
        Button { text: qsTr("Top"); onClicked: editor.sync.applyZonePreset("top") }
        Button { text: qsTr("Ring behind the screen"); onClicked: editor.sync.applyZonePreset("ring") }
        Item { Layout.fillWidth: true }
    }
    Hint {
        visible: editor.strips.length > 0
        text: qsTr("Drag a light part along its edge, pull its ends to cover less of it, or drag it to another edge. The white dot marks where its first LED is. Click a part to flip or test it.")
    }
}
