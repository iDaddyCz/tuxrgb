import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Flickable {
    id: page
    contentHeight: col.implicitHeight + 48
    clip: true
    ScrollBar.vertical: ScrollBar {}

    ColumnLayout {
        id: col
        x: 28; y: 12
        width: page.width - 56
        spacing: 10

        SectionTitle { text: qsTr("Startup") }
        CheckBox {
            text: qsTr("Start TuxRGB in the tray when you log in")
            checked: app.startAtLogin
            onToggled: app.startAtLogin = checked
        }
        CheckBox {
            text: qsTr("Start screen sync when TuxRGB starts")
            checked: app.syncOnLaunch
            onToggled: app.syncOnLaunch = checked
        }

        SectionTitle { text: qsTr("Finding lights") }
        RowLayout {
            spacing: 12
            Button { text: qsTr("Search again"); icon.name: "view-refresh"; onClicked: app.devices.scan() }
            Label {
                opacity: 0.8
                text: app.devices.count === 0 ? qsTr("No lights have answered yet")
                      : app.devices.count === 1 ? qsTr("1 light known") : qsTr("%1 lights known").arg(app.devices.count)
            }
        }
        Hint {
            text: qsTr("TuxRGB finds lights on your local network by itself: Govee (switch on “LAN Control” for each light in the Govee Home app), WLED, LIFX, WiZ, Yeelight (switch on “LAN Control” in the Yeelight app) and Shelly. Philips Hue, Home Assistant, OpenRGB and other MCP servers are set up in “Brands and bridges”.")
        }

        SectionTitle { text: qsTr("Add a light by its address") }
        Hint { text: qsTr("For a light that doesn't show up by itself, for example on another subnet.") }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            ComboBox {
                id: brand
                Layout.preferredWidth: 160
                textRole: "title"
                model: app.devices.drivers.filter(d => d.manualAddHint !== "")
            }
            TextField {
                id: address
                Layout.fillWidth: true
                placeholderText: brand.currentIndex >= 0 ? brand.model[brand.currentIndex].manualAddHint : ""
                onAccepted: addButton.clicked()
            }
            Button {
                id: addButton
                text: qsTr("Add")
                enabled: address.text.trim() !== "" && brand.currentIndex >= 0
                onClicked: {
                    app.devices.addByAddress(brand.model[brand.currentIndex].brand, address.text.trim())
                    address.text = ""
                }
            }
        }

        ColumnLayout {
            visible: app.firewallName !== ""
            Layout.fillWidth: true
            spacing: 8
            SectionTitle { text: qsTr("Firewall") }
            Hint {
                text: qsTr("This computer runs the %1 firewall. Govee, LIFX, WiZ and Yeelight lights send their replies to fixed UDP ports, and other devices reach the TuxRGB API over TCP; a firewall blocks both unless a rule allows them. If a light doesn't show up, run this once in a terminal, then search again:").arg(app.firewallName)
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                TextField {
                    Layout.fillWidth: true
                    readOnly: true
                    text: app.firewallCommand
                    font.family: "monospace"
                    Component.onCompleted: cursorPosition = 0
                }
                Button { text: qsTr("Copy"); icon.name: "edit-copy"; onClicked: app.copyText(app.firewallCommand) }
            }
        }

        SectionTitle { text: qsTr("About") }
        Hint {
            text: qsTr("TuxRGB %1. An independent app, not affiliated with any light maker.").arg(app.version)
        }
    }
}
