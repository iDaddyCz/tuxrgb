import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Flickable {
    id: page
    contentHeight: col.implicitHeight + 48
    clip: true
    ScrollBar.vertical: ScrollBar {}

    readonly property QtObject api: app.api
    property bool showKey: false
    readonly property string mcpUrl: api.localUrl + "/mcp"
    readonly property string claudeCommand: "claude mcp add --transport http tuxrgb " + mcpUrl
                                            + " --header \"Authorization: Bearer " + api.key + "\""

    ColumnLayout {
        id: col
        x: 28; y: 12
        width: page.width - 56
        spacing: 10

        SectionTitle { text: qsTr("HTTP API") }
        Hint {
            text: qsTr("Other programs, scripts, home automation and AI agents can read and set your lights and screen sync through TuxRGB. Every request needs the key below.")
        }
        RowLayout {
            spacing: 16
            Switch {
                text: qsTr("API on")
                checked: page.api.enabled
                onToggled: page.api.enabled = checked
            }
            CheckBox {
                text: qsTr("Reachable from other devices on the home network")
                enabled: page.api.enabled
                checked: page.api.lanAccess
                onToggled: page.api.lanAccess = checked
            }
            Label { text: qsTr("Port") }
            SpinBox {
                from: 1024; to: 65535
                editable: true
                value: page.api.port
                textFromValue: v => String(v)
                valueFromText: t => parseInt(t)
                onValueModified: page.api.port = value
            }
        }
        Label {
            text: page.api.status
            color: page.api.enabled && !page.api.listening ? "#d85a30" : page.palette.text
            opacity: 0.85
        }
        GridLayout {
            visible: page.api.listening
            columns: 2
            columnSpacing: 16
            rowSpacing: 4
            Label { text: qsTr("This computer") }
            Label { text: page.api.localUrl + "/api/v1"; font.family: "monospace" }
            Label { text: qsTr("Home network"); visible: page.api.lanUrl !== "" }
            Label { text: page.api.lanUrl + "/api/v1"; font.family: "monospace"; visible: page.api.lanUrl !== "" }
            Label { text: qsTr("Live events") }
            Label { text: "/api/v1/events"; font.family: "monospace" }
            Label { text: qsTr("MCP") }
            Label { text: "/mcp"; font.family: "monospace" }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Label { text: qsTr("Key") }
            TextField {
                Layout.fillWidth: true
                readOnly: true
                font.family: "monospace"
                echoMode: page.showKey ? TextInput.Normal : TextInput.Password
                text: page.api.key
            }
            Button { text: page.showKey ? qsTr("Hide") : qsTr("Show"); onClicked: page.showKey = !page.showKey }
            Button { text: qsTr("Copy"); icon.name: "edit-copy"; onClicked: app.copyText(page.api.key) }
            Button { text: qsTr("New key"); onClicked: newKeyDialog.open() }
        }

        SectionTitle { text: qsTr("Use TuxRGB from an AI agent (MCP)") }
        Hint {
            text: qsTr("Agents that connect over HTTP use the MCP address above with the key as a Bearer token. For Claude Code, run this once (it includes your key):")
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            TextField {
                Layout.fillWidth: true
                readOnly: true
                font.family: "monospace"
                text: "claude mcp add --transport http tuxrgb " + page.mcpUrl + " --header \"Authorization: Bearer …\""
                Component.onCompleted: cursorPosition = 0
            }
            Button { text: qsTr("Copy"); icon.name: "edit-copy"; onClicked: app.copyText(page.claudeCommand) }
        }
        Hint {
            text: qsTr("Agents that start their tools as a command can run “tuxrgb mcp” instead; it reads the key from TuxRGB's settings by itself.")
        }

        SectionTitle { text: qsTr("Webhooks") }
        Hint {
            text: qsTr("TuxRGB sends a POST with JSON {event, time, data} to each address when lights or screen sync change. The X-TuxRGB-Signature-256 header is “sha256=” and the HMAC-SHA256 of the body with the webhook's secret. Events: %1.").arg("light.changed, light.added, light.removed, sync.changed, sync.settings")
        }
        Repeater {
            model: page.api.webhooks
            RowLayout {
                required property var modelData
                required property int index
                Layout.fillWidth: true
                spacing: 8
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 0
                    Label { text: modelData.url + "  ·  " + modelData.events; elide: Text.ElideRight; Layout.fillWidth: true }
                    Label { text: modelData.status; opacity: 0.7; elide: Text.ElideRight; Layout.fillWidth: true }
                }
                Button { text: qsTr("Test"); onClicked: page.api.testWebhook(index) }
                Button { text: qsTr("Copy secret"); onClicked: app.copyText(page.api.webhookSecret(index)) }
                Button { text: qsTr("Remove"); onClicked: page.api.removeWebhook(index) }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            TextField { id: hookUrl; Layout.fillWidth: true; placeholderText: "http://192.168.1.10:1880/tuxrgb" }
            TextField { id: hookEvents; Layout.preferredWidth: 260; placeholderText: qsTr("Events, comma-separated (empty: all)") }
            Button {
                text: qsTr("Add")
                enabled: hookUrl.text.trim() !== ""
                onClicked: { page.api.addWebhook(hookUrl.text.trim(), hookEvents.text); hookUrl.text = ""; hookEvents.text = "" }
            }
        }
    }

    Dialog {
        id: newKeyDialog
        anchors.centerIn: parent
        modal: true
        title: qsTr("Make a new key?")
        standardButtons: Dialog.Ok | Dialog.Cancel
        Label {
            width: 380
            wrapMode: Text.WordWrap
            text: qsTr("Programs and agents that use the current key stop working until you give them the new one.")
        }
        onAccepted: page.api.newKey()
    }
}
