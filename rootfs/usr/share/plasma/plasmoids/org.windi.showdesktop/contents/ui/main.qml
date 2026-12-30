/* SPDX-License-Identifier: GPL-3.0-or-later */
import QtQuick
import QtQuick.Layouts
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore
import org.kde.plasma.plasma5support as P5Support
import org.kde.kirigami as Kirigami

PlasmoidItem {
    id: root
    readonly property bool vertical: Plasmoid.formFactor === PlasmaCore.Types.Vertical
    preferredRepresentation: fullRepresentation
    P5Support.DataSource { id: shell; engine: "executable"; onNewData: source => disconnectSource(source) }
    fullRepresentation: Item {
        Layout.minimumWidth: root.vertical ? 0 : 12
        Layout.maximumWidth: root.vertical ? Infinity : 12
        Layout.minimumHeight: root.vertical ? 12 : 0
        Layout.maximumHeight: root.vertical ? 12 : Infinity
        Accessible.role: Accessible.Button
        Accessible.name: i18n("Show desktop")
        Rectangle {
            anchors.centerIn: parent
            width: root.vertical ? parent.width * 0.4 : 1
            height: root.vertical ? 1 : parent.height * 0.4
            color: Kirigami.Theme.textColor
            opacity: mouse.containsMouse ? 0.7 : 0.2
        }
        PlasmaCore.ToolTipArea {
            anchors.fill: parent
            mainText: i18n("Show desktop")
            MouseArea {
                id: mouse
                anchors.fill: parent; hoverEnabled: true
                onClicked: shell.connectSource("dbus-send --session --type=method_call --dest=org.kde.kglobalaccel /component/kwin org.kde.kglobalaccel.Component.invokeShortcut 'string:Show Desktop'")
            }
        }
    }
}
