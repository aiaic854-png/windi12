import QtQuick

Rectangle {
    id: root
    color: "#05080f"
    property int stage

    Image {
        id: logo
        anchors.centerIn: parent
        anchors.verticalCenterOffset: -parent.height * 0.06
        source: "file:///usr/share/icons/hicolor/scalable/apps/windi-logo.svg"
        sourceSize: Qt.size(150, 150)
    }
    Item {   // five dots chasing each other
        anchors { horizontalCenter: parent.horizontalCenter; top: logo.bottom; topMargin: root.height * 0.10 }
        width: 40; height: 40
        Repeater {
            model: 5
            Item {
                id: arm
                required property int index
                anchors.fill: parent
                Rectangle { width: 6; height: 6; radius: 3; color: ["#2ff3e0", "#25a8ff", "#4b6bff", "#9a5cff", "#ff5fb0"][arm.index]; anchors.horizontalCenter: parent.horizontalCenter }
                SequentialAnimation on rotation {
                    loops: Animation.Infinite
                    PauseAnimation { duration: arm.index * 110 }
                    NumberAnimation { from: 0; to: 360; duration: 1300; easing.type: Easing.InOutSine }
                    PauseAnimation { duration: (4 - arm.index) * 110 }
                }
            }
        }
    }
}
