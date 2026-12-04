import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Name, apps and lights of one screen sync profile. The look (brightness, saturation...) is
// set with the sliders on the Screen sync page, which always show the active profile.
Dialog {
    id: dlg
    readonly property QtObject profiles: app.sync.profiles
    property string profileId
    property var chosen: []        // light ids when only some lights take part
    property string problem
    modal: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(540, Overlay.overlay ? Overlay.overlay.width - 40 : 540)
    title: qsTr("Screen sync profile")
    standardButtons: Dialog.Save | Dialog.Cancel

    function openFor(id) {
        const p = profiles.list.find(x => x.id === id)
        if (!p) return
        profileId = id
        nameField.text = p.name
        appsField.text = (p.apps || []).join(", ")
        chosen = (p.lights || []).slice()
        someLights.checked = chosen.length > 0
        allLights.checked = chosen.length === 0
        fpsBox.value = p.settings.fps || 30
        problem = ""
        open()
    }

    onAccepted: {
        const e = profiles.update(profileId, { name: nameField.text, apps: appsField.text,
                                               lights: someLights.checked ? chosen : [], fps: fpsBox.value })
        if (e !== "") { problem = e; open() }
    }

    // sized by its content, so the wrapped hint and the light list are counted in full
    contentHeight: body.implicitHeight

    ColumnLayout {
        id: body
        width: parent.width
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            Label { text: qsTr("Name"); Layout.preferredWidth: 96 }
            TextField { id: nameField; Layout.fillWidth: true }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            Label { text: qsTr("Start with"); Layout.preferredWidth: 96 }
            TextField {
                id: appsField
                Layout.fillWidth: true
                placeholderText: qsTr("for example: mpv, Cyberpunk2077.exe")
            }
        }
        Hint {
            text: qsTr("While one of these apps runs, this profile is used and screen sync starts; when it quits, sync stops and the earlier profile comes back. Give program names as a process list shows them, or desktop file names, separated by commas.")
        }

        SectionTitle { text: qsTr("Lights"); Layout.topMargin: 6 }
        RadioButton { id: allLights; text: qsTr("Every light set to follow the screen") }
        RadioButton { id: someLights; text: qsTr("Only these:") }
        ScrollView {
            id: lightScroll
            visible: someLights.checked
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(lightCol.implicitHeight, 112)
            Layout.leftMargin: 24
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            clip: true
            ColumnLayout {
                id: lightCol
                width: lightScroll.availableWidth
                spacing: 0
                Repeater {
                    model: app.devices
                    CheckBox {
                        required property QtObject device
                        visible: device.canSync
                        Layout.fillWidth: true
                        text: device.name + (device.inSync ? "" : "  ·  " + qsTr("not following the screen"))
                        checked: dlg.chosen.indexOf(device.id) >= 0
                        onToggled: dlg.chosen = checked ? dlg.chosen.concat([device.id]) : dlg.chosen.filter(i => i !== device.id)
                    }
                }
            }
        }

        Label {
            visible: dlg.problem !== ""
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: "#d85a30"
            text: dlg.problem
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 6
            spacing: 12
            Label { text: qsTr("Pictures per second") }
            SpinBox { id: fpsBox; from: 5; to: 60; editable: true }
            Item { Layout.fillWidth: true }
            Button {
                text: qsTr("Delete")
                icon.name: "edit-delete"
                visible: dlg.profiles.list.length > 1
                onClicked: { dlg.profiles.remove(dlg.profileId); dlg.reject() }
            }
        }
    }
}
