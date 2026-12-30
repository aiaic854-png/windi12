import QtQuick
import QtQuick.Layouts
import QtQuick.Effects
import org.kde.plasma.components as PC3
import org.kde.plasma.private.mpris as Mpris
import org.kde.kirigami as Kirigami

// What is playing right now, whichever app it comes from.
Rectangle {
    id: card
    required property var player
    readonly property bool playing: player?.playbackStatus === Mpris.PlaybackStatus.Playing
    visible: player !== null && player !== undefined && (player.track ?? "").length > 0
    Layout.fillWidth: true
    implicitHeight: 68
    radius: 12
    color: Qt.alpha(Kirigami.Theme.textColor, 0.06)
    border { width: 1; color: Qt.alpha(Kirigami.Theme.textColor, 0.08) }

    RowLayout {
        anchors { fill: parent; margins: 10 }
        spacing: 12
        Item {
            Layout.preferredWidth: 48; Layout.preferredHeight: 48
            Rectangle { id: shape; anchors.fill: parent; radius: 8; color: Qt.alpha(Kirigami.Theme.highlightColor, 0.18); layer.enabled: true }
            Kirigami.Icon { roundToIconSize: false; anchors.centerIn: parent; width: 26; height: 26; source: "emblem-music-symbolic"; isMask: true; color: Kirigami.Theme.highlightColor; visible: cover.status !== Image.Ready }
            Image { id: cover; anchors.fill: parent; source: card.player?.artUrl ?? ""; asynchronous: true; fillMode: Image.PreserveAspectCrop; sourceSize { width: 96; height: 96 } visible: false }
            MultiEffect { anchors.fill: parent; source: cover; maskEnabled: true; maskSource: shape; visible: cover.status === Image.Ready }
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 1
            PC3.Label { text: card.player?.track ?? ""; textFormat: Text.PlainText; font { pixelSize: 13; weight: Font.DemiBold } elide: Text.ElideRight; Layout.fillWidth: true }
            PC3.Label { text: card.player?.artist || card.player?.identity || ""; textFormat: Text.PlainText; font.pixelSize: 11; opacity: 0.7; elide: Text.ElideRight; Layout.fillWidth: true }
        }
        component Key: PC3.ToolButton { display: PC3.AbstractButton.IconOnly; Layout.preferredWidth: 34; Layout.preferredHeight: 34 }
        Key { icon.name: "media-skip-backward-symbolic"; text: i18n("Previous"); enabled: card.player?.canGoPrevious ?? false; onClicked: card.player.Previous() }
        Key { icon.name: card.playing ? "media-playback-pause-symbolic" : "media-playback-start-symbolic"; text: card.playing ? i18n("Pause") : i18n("Play"); onClicked: card.player.PlayPause() }
        Key { icon.name: "media-skip-forward-symbolic"; text: i18n("Next"); enabled: card.player?.canGoNext ?? false; onClicked: card.player.Next() }
    }
}
