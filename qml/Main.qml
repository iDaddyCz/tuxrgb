import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1000; height: 680
    minimumWidth: 800; minimumHeight: 560
    title: "TuxRGB"

    property string view: "sync"          // light | group | sync | settings
    property QtObject currentLight: null
    property QtObject currentGroup: null
    property string startPage: ""
    property int settingsTab: 0
    onStartPageChanged: {
        if (startPage === "light" && app.devices.count > 0) { currentLight = app.devices.deviceAt(0); view = "light" }
        else if (startPage === "group" && app.devices.groups.count > 0) { currentGroup = app.devices.groups.groupAt(0); view = "group" }
        else if (startPage.startsWith("settings-")) { settingsTab = ["general", "brands", "api"].indexOf(startPage.slice(9)); view = "settings" }
        else if (startPage !== "") view = startPage
    }
    onClosing: app.windowClosed()
    // the shown light can go away by itself (a locked Shelly makes way for its outputs)
    onCurrentLightChanged: if (!currentLight && view === "light") view = "sync"

    function kindIcon(kind) {
        return kind === "switch" ? "system-shutdown" : kind === "pc" ? "computer" : kind === "strip" ? "draw-line"
             : kind === "remote" ? "network-server" : "brightness-high"
    }
    function groupOf(kind) { return kind === "switch" || kind === "pc" ? kind : "light" }
    function forgetLight(d) {
        view = "sync"
        currentLight = null
        app.devices.forget(d)
    }
    // a new group starts with the light on screen, if there is one
    function newGroup() {
        currentGroup = app.devices.groups.create(qsTr("New group"), view === "light" && currentLight ? [currentLight.id] : [])
        view = "group"
    }
    function deleteGroup(g) {
        view = "sync"
        currentGroup = null
        app.devices.groups.remove(g)
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            Layout.preferredWidth: 230
            Layout.fillHeight: true
            color: Qt.tint(win.palette.window, Qt.rgba(0, 0, 0, 0.06))

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 8
                spacing: 2

                Flickable {
                    id: lightList
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    contentHeight: groups.implicitHeight
                    ScrollBar.vertical: ScrollBar {}

                    ColumnLayout {
                        id: groups
                        width: lightList.width
                        spacing: 2

                        Item {
                            Layout.fillWidth: true
                            implicitHeight: 28
                            ItemDelegate {
                                anchors.fill: parent
                                enabled: false
                                contentItem: Label { text: qsTr("Groups"); opacity: 0.6; leftPadding: 0 }
                            }
                            ToolButton {
                                anchors.right: parent.right
                                anchors.rightMargin: 14   // clear of the scroll bar
                                anchors.verticalCenter: parent.verticalCenter
                                icon.name: "list-add"
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("New group: switch, dim and colour several lights together")
                                onClicked: win.newGroup()
                            }
                        }
                        Repeater {
                            model: app.devices.groups
                            NavItem {
                                required property QtObject group
                                text: group.name
                                icon.name: "object-group"
                                selected: win.view === "group" && win.currentGroup === group
                                dot: group.lightCount === 0 ? "transparent" : !group.online ? "#d85a30" : group.busy ? "#7f77dd" : group.on ? "#1d9e75" : "transparent"
                                ToolTip.visible: hovered
                                ToolTip.delay: 600
                                ToolTip.text: group.lightCount === 1 ? qsTr("1 light") : qsTr("%1 lights").arg(group.lightCount)
                                onClicked: { win.currentGroup = group; win.view = "group" }
                            }
                        }

                        Repeater {
                            model: [{ key: "light", title: qsTr("Lights") },
                                    { key: "pc", title: qsTr("PC lighting") },
                                    { key: "switch", title: qsTr("Switches and plugs") }]
                            ColumnLayout {
                                id: group
                                required property var modelData
                                readonly property bool collapsible: modelData.key === "switch"
                                property bool open: !collapsible
                                property int members: 0
                                Layout.fillWidth: true
                                spacing: 2
                                visible: members > 0 || modelData.key === "light"

                                ItemDelegate {
                                    Layout.fillWidth: true
                                    implicitHeight: 28
                                    enabled: group.collapsible
                                    contentItem: Label {
                                        text: group.modelData.title + (group.collapsible ? "  (" + group.members + ")  " + (group.open ? "▾" : "▸") : "")
                                        opacity: 0.6
                                        leftPadding: 0
                                    }
                                    onClicked: group.open = !group.open
                                }
                                Repeater {
                                    model: app.devices
                                    NavItem {
                                        required property QtObject device
                                        readonly property bool member: win.groupOf(device.kind) === group.modelData.key
                                        onMemberChanged: group.members += member ? 1 : -1
                                        Component.onCompleted: if (member) group.members += 1
                                        Component.onDestruction: if (member) group.members -= 1
                                        visible: member && group.open
                                        text: device.name
                                        icon.name: win.kindIcon(device.kind)
                                        selected: win.view === "light" && win.currentLight === device
                                        dot: !device.online ? "#d85a30" : device.busy ? "#7f77dd" : device.on ? "#1d9e75" : "transparent"
                                        ToolTip.visible: hovered
                                        ToolTip.delay: 600
                                        ToolTip.text: [device.brandTitle, device.model, device.address].filter(t => t !== "").join(" · ")
                                        onClicked: { win.currentLight = device; win.view = "light" }
                                    }
                                }
                                Label {
                                    visible: group.modelData.key === "light" && app.devices.count === 0
                                    text: qsTr("Searching for lights…")
                                    opacity: 0.6
                                    Layout.leftMargin: 8
                                }
                            }
                        }
                    }
                }

                Label { text: qsTr("Modes"); opacity: 0.6; Layout.leftMargin: 8; Layout.topMargin: 14; Layout.bottomMargin: 2 }
                NavItem {
                    text: qsTr("Screen sync")
                    icon.name: "monitor"
                    selected: win.view === "sync"
                    dot: app.sync.active ? "#7f77dd" : "transparent"
                    onClicked: win.view = "sync"
                }
                NavItem {
                    text: qsTr("Settings")
                    icon.name: "configure"
                    selected: win.view === "settings"
                    onClicked: win.view = "settings"
                }
            }
        }
        Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: win.palette.mid; opacity: 0.4 }

        Loader {
            Layout.fillWidth: true
            Layout.fillHeight: true
            sourceComponent: win.view === "light" && win.currentLight ? lightPage
                             : win.view === "group" && win.currentGroup ? groupPage
                             : win.view === "settings" ? settingsPage : syncPage
        }
    }

    Component { id: lightPage; LightPage { light: win.currentLight; onForgetRequested: d => win.forgetLight(d) } }
    Component { id: groupPage; GroupPage { group: win.currentGroup; onDeleteRequested: g => win.deleteGroup(g) } }
    Component { id: syncPage; SyncPage { active: win.visible } }
    Component { id: settingsPage; SettingsPage {} }
}
