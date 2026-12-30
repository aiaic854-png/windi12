import QtQuick
import QtQuick.Effects

// The profile picture, or the first letter of the name on the same colours as the sign-in screen.
Rectangle {
    id: avatar
    property string name
    property url picture
    radius: width / 2
    gradient: Gradient { orientation: Gradient.Horizontal; GradientStop { position: 0; color: "#22b8e6" } GradientStop { position: 0.55; color: "#3a60f2" } GradientStop { position: 1; color: "#9a5cff" } }
    Text { visible: face.status !== Image.Ready; anchors.centerIn: parent; text: avatar.name.charAt(0).toUpperCase(); color: "white"; font { family: "Inter"; pixelSize: avatar.width * 0.46; weight: Font.DemiBold } }
    Image { id: face; anchors.fill: parent; source: avatar.picture; sourceSize: Qt.size(width * 2, height * 2); fillMode: Image.PreserveAspectCrop; asynchronous: true; visible: false }
    Item { id: shape; anchors.fill: parent; layer.enabled: true; visible: false; Rectangle { anchors.fill: parent; radius: width / 2 } }
    MultiEffect { anchors.fill: parent; source: face; maskEnabled: true; maskSource: shape; visible: face.status === Image.Ready }
}
