import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: root
    spacing: 0

    RowLayout {
        Layout.fillWidth: true
        Layout.leftMargin: 28
        Layout.topMargin: 20
        Layout.rightMargin: 28
        spacing: 24
        Label { text: qsTr("Settings"); font.pixelSize: 20 }
        TabBar {
            id: tabs
            Layout.fillWidth: true
            currentIndex: Math.max(0, win.settingsTab)
            TabButton { text: qsTr("General") }
            TabButton { text: qsTr("Brands and bridges") }
            TabButton { text: qsTr("API and MCP") }
        }
    }

    StackLayout {
        Layout.fillWidth: true
        Layout.fillHeight: true
        currentIndex: tabs.currentIndex
        SettingsGeneral {}
        SettingsBrands {}
        SettingsApi {}
    }
}
