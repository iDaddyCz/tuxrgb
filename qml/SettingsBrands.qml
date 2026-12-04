import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Flickable {
    id: page
    contentHeight: col.implicitHeight + 48
    clip: true
    ScrollBar.vertical: ScrollBar {}

    readonly property QtObject hue: app.devices.driver("hue")
    readonly property QtObject ha: app.devices.driver("homeassistant")
    readonly property QtObject orgb: app.devices.driver("openrgb")
    readonly property QtObject mcp: app.devices.driver("mcp")
    readonly property QtObject goveeBt: app.devices.driver("govee") ? app.devices.driver("govee").bluetooth : null

    ColumnLayout {
        id: col
        x: 28; y: 12
        width: page.width - 56
        spacing: 10

        SectionTitle { text: qsTr("Status") }
        GridLayout {
            columns: 2
            columnSpacing: 16
            rowSpacing: 4
            Repeater {
                model: app.devices.drivers
                delegate: Label {
                    required property var modelData
                    readonly property QtObject drv: app.devices.driver(modelData.brand)
                    Layout.row: index
                    Layout.column: 0
                    required property int index
                    text: modelData.title
                }
            }
            Repeater {
                model: app.devices.drivers
                delegate: Label {
                    required property var modelData
                    required property int index
                    readonly property QtObject drv: app.devices.driver(modelData.brand)
                    Layout.row: index
                    Layout.column: 1
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    opacity: 0.8
                    readonly property int lights: app.devices.count >= 0 ? app.devices.brandCount(modelData.brand) : 0
                    text: [lights === 1 ? qsTr("1 light") : lights > 1 ? qsTr("%1 lights").arg(lights) : qsTr("None found"),
                           drv ? drv.status : ""].filter(t => t !== "").join("  ·  ")
                }
            }
        }

        SectionTitle { text: qsTr("Govee over Bluetooth"); visible: page.goveeBt !== null }
        Hint {
            visible: page.goveeBt !== null
            text: qsTr("Govee lights are controlled over the network when LAN Control is on in the Govee Home app. Bluetooth reaches lights that have it off, and takes over when a light stops answering on the network. Screen sync always needs the network. Searching means a short Bluetooth scan every 30 seconds, which costs a little power.")
        }
        RowLayout {
            visible: page.goveeBt !== null
            Layout.fillWidth: true
            spacing: 12
            Switch {
                text: qsTr("Use Bluetooth")
                checked: page.goveeBt && page.goveeBt.enabled
                onToggled: page.goveeBt.enabled = checked
            }
            Label {
                Layout.fillWidth: true
                elide: Text.ElideRight
                opacity: 0.8
                text: page.goveeBt ? page.goveeBt.status : ""
            }
        }
        RowLayout {
            visible: page.goveeBt !== null && page.goveeBt.help !== ""
            Layout.fillWidth: true
            spacing: 8
            Hint { text: page.goveeBt ? page.goveeBt.help : "" }
            Button {
                text: qsTr("Copy command")
                onClicked: app.copyText(page.goveeBt.help.slice(page.goveeBt.help.lastIndexOf(": ") + 2))
            }
        }

        SectionTitle { text: "Philips Hue" }
        Hint {
            text: qsTr("Press the round button on the Hue bridge, then choose Pair within 30 seconds. Bridges on your network show up here by themselves.")
        }
        Repeater {
            model: page.hue ? page.hue.unpaired : []
            RowLayout {
                required property string modelData
                spacing: 8
                Label { text: qsTr("Bridge at %1").arg(modelData) }
                Button { text: qsTr("Pair"); onClicked: page.hue.pair(modelData) }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            TextField { id: hueHost; Layout.fillWidth: true; placeholderText: qsTr("Bridge IP address (only if it isn't listed)") }
            Button { text: qsTr("Pair"); enabled: hueHost.text.trim() !== ""; onClicked: page.hue.pair(hueHost.text.trim()) }
            Button {
                text: qsTr("Unpair all")
                visible: page.hue && page.hue.bridgeCount > 0
                onClicked: page.hue.unpairAll()
            }
        }

        SectionTitle { text: "Home Assistant" }
        Hint {
            text: qsTr("Controls every light Home Assistant knows. Create a long-lived access token in Home Assistant (your profile → Security) and paste it here. The token stays in TuxRGB's settings file, readable only by you.")
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            TextField {
                id: haUrl
                Layout.fillWidth: true
                placeholderText: "http://homeassistant.local:8123"
                text: page.ha ? page.ha.url : ""
            }
            TextField {
                id: haToken
                Layout.fillWidth: true
                echoMode: TextInput.Password
                placeholderText: page.ha && page.ha.hasToken ? qsTr("Token saved (leave empty to keep it)") : qsTr("Long-lived access token")
            }
            Button {
                text: qsTr("Connect")
                enabled: haUrl.text.trim() !== "" && (haToken.text !== "" || (page.ha && page.ha.hasToken))
                onClicked: { page.ha.connectTo(haUrl.text.trim(), haToken.text); haToken.text = "" }
            }
            Button {
                text: qsTr("Disconnect")
                visible: page.ha && page.ha.hasToken
                onClicked: page.ha.disconnectAll()
            }
        }

        SectionTitle { text: "OpenRGB" }
        Hint {
            text: qsTr("PC lighting (RAM, fans, keyboards, motherboards) through the OpenRGB SDK server. Start OpenRGB with its SDK server on (usually port 6742). If another program also sets those colours, the last one to write wins.")
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            TextField {
                id: orgbServer
                Layout.fillWidth: true
                placeholderText: "127.0.0.1:6742"
                text: page.orgb ? page.orgb.server : ""
            }
            Button { text: qsTr("Connect"); onClicked: page.orgb.setServer(orgbServer.text.trim()) }
        }

        SectionTitle { text: qsTr("MCP servers") }
        Hint {
            text: qsTr("Lights exposed by other MCP servers: another computer running TuxRGB (its /mcp address and API key), or Home Assistant's MCP server (http://homeassistant.local:8123/api/mcp with a long-lived token).")
        }
        Repeater {
            model: page.mcp ? page.mcp.servers : []
            RowLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: 8
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 0
                    Label { text: modelData.name + "  ·  " + modelData.url; elide: Text.ElideRight; Layout.fillWidth: true }
                    Label { text: modelData.status; opacity: 0.7; elide: Text.ElideRight; Layout.fillWidth: true }
                }
                Button { text: qsTr("Remove"); onClicked: page.mcp.removeServer(modelData.name) }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            TextField { id: mcpName; Layout.preferredWidth: 140; placeholderText: qsTr("Name") }
            TextField { id: mcpUrl; Layout.fillWidth: true; placeholderText: "http://192.168.1.20:8780/mcp" }
            TextField { id: mcpToken; Layout.preferredWidth: 200; echoMode: TextInput.Password; placeholderText: qsTr("Key or token") }
            Button {
                text: qsTr("Add")
                enabled: mcpUrl.text.trim() !== ""
                onClicked: {
                    page.mcp.addServer(mcpName.text, mcpUrl.text.trim(), mcpToken.text)
                    mcpName.text = ""; mcpUrl.text = ""; mcpToken.text = ""
                }
            }
        }
    }
}
