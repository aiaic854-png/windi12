import QtQuick
import QtQuick.Shapes
import org.kde.plasma.components as PC3
import org.kde.kirigami as Kirigami

// A round gauge: how much of something is in use.
Column {
    id: ring
    property string label
    property real value: 0                 // 0..100
    property color tint: Kirigami.Theme.highlightColor
    property bool known: true
    spacing: 6
    Accessible.role: Accessible.Indicator
    Accessible.name: known ? label + " " + Math.round(value) + "%" : label
    Item {
        width: 78; height: 78
        anchors.horizontalCenter: parent.horizontalCenter
        Shape {
            anchors.fill: parent
            preferredRendererType: Shape.CurveRenderer
            component Arc: ShapePath {
                id: arc
                property real part: 1
                strokeWidth: 8; fillColor: "transparent"; capStyle: ShapePath.RoundCap
                PathAngleArc { centerX: 39; centerY: 39; radiusX: 34; radiusY: 34; startAngle: -90; sweepAngle: 360 * arc.part }
            }
            Arc { strokeColor: Qt.alpha(Kirigami.Theme.textColor, 0.10) }
            Arc { strokeColor: ring.known ? ring.tint : "transparent"; part: Math.max(0.005, ring.shown / 100) }
        }
        PC3.Label { anchors.centerIn: parent; text: ring.known ? Math.round(ring.value) + "%" : "–"; font { pixelSize: 16; weight: Font.DemiBold } }
    }
    PC3.Label { anchors.horizontalCenter: parent.horizontalCenter; text: ring.label; font.pixelSize: 12; opacity: 0.75 }
    property real shown: known ? value : 0
    Behavior on shown { NumberAnimation { duration: 500; easing.type: Easing.OutCubic } }
}
