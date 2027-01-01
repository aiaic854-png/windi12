import QtQuick
import QtQuick.Layouts
import org.kde.plasma.components as PC3
import org.kde.kirigami as Kirigami

// The weather on a sky that looks like it.
Rectangle {
    id: card
    required property var weather
    property bool choosing: false          // the search for a city is open
    readonly property bool asking: !weather.set || choosing
    readonly property string kind: weather.now ? weather.kind(weather.now.code) : "clear"
    readonly property bool day: weather.now ? weather.now.day : true
    readonly property var sky: !day ? ["#141c45", "#3a3f8f"] : kind === "clear" ? ["#2f86f0", "#6cc3ff"] : kind === "partly" ? ["#4286d8", "#8fbfe8"] : kind === "snow" ? ["#6d8fc0", "#b3c9e6"] : ["#4d6283", "#8397b5"]
    Layout.fillWidth: true
    implicitHeight: 226
    radius: 14
    gradient: Gradient { GradientStop { position: 0; color: card.sky[0] } GradientStop { position: 1; color: card.sky[1] } }
    readonly property string loaded: Qt.formatTime(new Date(weather.loadedAt), Qt.locale().timeFormat(Locale.ShortFormat))
    function excuse(trouble) { return trouble === "busy" ? i18n("The weather service is busy. Windi tries again in a few minutes.") : i18n("The weather can't be reached. Is this PC online?") }
    component Words: Text { color: "white"; textFormat: Text.PlainText; font { family: Kirigami.Theme.defaultFont.family; pixelSize: 12 } }

    // ---- the weather
    ColumnLayout {
        visible: !card.asking
        anchors { fill: parent; margins: 16; topMargin: 12 }
        spacing: 2
        RowLayout {
            Layout.fillWidth: true
            Words { text: card.weather.city; font { pixelSize: 14; weight: Font.DemiBold } elide: Text.ElideRight; Layout.fillWidth: true }
            Rectangle {
                implicitWidth: change.implicitWidth + 20; implicitHeight: 24; radius: 12; color: changeArea.containsMouse ? "#40ffffff" : "#22ffffff"
                Words { id: change; anchors.centerIn: parent; text: i18n("Change"); font.pixelSize: 11 }
                Accessible.role: Accessible.Button; Accessible.name: i18n("Change the city"); Accessible.onPressAction: card.choosing = true
                MouseArea { id: changeArea; anchors.fill: parent; hoverEnabled: true; onClicked: card.choosing = true }
            }
        }
        RowLayout {
            visible: card.weather.now !== null
            spacing: 12
            Words { text: card.weather.now ? card.weather.degrees(card.weather.now.temperature) : ""; font { pixelSize: 54; weight: Font.DemiBold; letterSpacing: -2 } }
            Kirigami.Icon { roundToIconSize: false; source: card.weather.now ? card.weather.icon(card.weather.now.code, card.weather.now.day) : ""; Layout.preferredWidth: 60; Layout.preferredHeight: 60 }
            ColumnLayout {
                spacing: 1
                Words { text: card.weather.now ? card.weather.words(card.weather.now.code, card.weather.now.day) : ""; font { pixelSize: 14; weight: Font.DemiBold } Layout.fillWidth: true; elide: Text.ElideRight }
                Words { visible: card.weather.days.length > 0; text: card.weather.days.length > 0 ? i18n("High %1 · low %2", card.weather.degrees(card.weather.days[0].high), card.weather.degrees(card.weather.days[0].low)) : ""; opacity: 0.85 }
            }
        }
        Words {
            visible: card.weather.now === null || card.weather.trouble !== ""
            text: card.weather.trouble !== "" ? (card.weather.now ? (card.weather.trouble === "busy" ? i18n("The service is busy: this is from %1", card.loaded) : i18n("No internet: this is from %1", card.loaded)) : card.excuse(card.weather.trouble)) : i18n("Looking outside…")
            opacity: 0.9; wrapMode: Text.Wrap; Layout.fillWidth: true
        }
        Item { Layout.fillHeight: true }
        Row {
            Layout.fillWidth: true
            Repeater {
                model: card.weather.hours
                Column {
                    required property var modelData
                    width: (card.width - 32) / 6; spacing: 3
                    Words { anchors.horizontalCenter: parent.horizontalCenter; text: Qt.formatTime(new Date(modelData.time), Qt.locale().timeFormat(Locale.ShortFormat).replace(/[:.]mm/, "")); font.pixelSize: 11; opacity: 0.85 }
                    Kirigami.Icon { roundToIconSize: false; anchors.horizontalCenter: parent.horizontalCenter; width: 28; height: 28; source: card.weather.icon(modelData.code, modelData.day) }
                    Words { anchors.horizontalCenter: parent.horizontalCenter; text: card.weather.degrees(modelData.temperature); font { pixelSize: 13; weight: Font.DemiBold } }
                }
            }
        }
    }

    // ---- which city?
    ColumnLayout {
        visible: card.asking
        anchors { fill: parent; margins: 16; topMargin: 14 }
        spacing: 8
        Words { text: i18n("Weather for your city"); font { pixelSize: 15; weight: Font.DemiBold } }
        Rectangle {
            Layout.fillWidth: true; implicitHeight: 36; radius: 18; color: "#33ffffff"; border { width: field.activeFocus ? 2 : 1; color: field.activeFocus ? "white" : "#66ffffff" }
            TextInput {
                id: field
                anchors { left: parent.left; right: parent.right; leftMargin: 16; rightMargin: 16; verticalCenter: parent.verticalCenter }
                color: "white"; selectionColor: "#80ffffff"; clip: true
                font { family: Kirigami.Theme.defaultFont.family; pixelSize: 13 }
                Accessible.name: i18n("City")
                property var found: []
                property string state_: ""        // "", "looking", "none", "offline" or "busy"
                function look() {
                    const words = text.trim(); if (words.length < 2) return
                    state_ = "looking"
                    card.weather.find(words, (places, trouble) => { if (words !== text.trim()) return; found = places ?? []; state_ = places === null ? trouble : places.length === 0 ? "none" : "" })
                }
                onTextChanged: { found = []; state_ = ""; if (text.trim().length > 1) wait.restart(); else wait.stop() }
                onAccepted: { if (found.length > 0) card.take(found[0]); else look() }
                Keys.onEscapePressed: event => { if (card.choosing) card.choosing = false; else event.accepted = false }
                Timer { id: wait; interval: 500; onTriggered: field.look() }
                Words { visible: field.text.length === 0; text: i18n("Type a city"); font: field.font; opacity: 0.8 }
            }
        }
        ListView {
            visible: field.found.length > 0
            Layout.fillWidth: true; Layout.fillHeight: true
            clip: true; boundsBehavior: Flickable.StopAtBounds
            model: field.found
            delegate: Rectangle {
                id: place
                required property var modelData
                width: ListView.view.width; height: 32; radius: 8; color: placeArea.containsMouse ? "#33ffffff" : "transparent"
                Accessible.role: Accessible.Button; Accessible.name: modelData.name + ", " + modelData.region; Accessible.onPressAction: card.take(modelData)
                Row {
                    anchors { left: parent.left; leftMargin: 10; verticalCenter: parent.verticalCenter }
                    spacing: 8
                    Words { id: placeName; text: place.modelData.name; font { pixelSize: 13; weight: Font.DemiBold } }
                    Words { text: place.modelData.region; opacity: 0.85; elide: Text.ElideRight; width: Math.min(implicitWidth, place.width - placeName.width - 34); anchors.baseline: placeName.baseline }
                }
                MouseArea { id: placeArea; anchors.fill: parent; hoverEnabled: true; onClicked: card.take(place.modelData) }
            }
        }
        Words {
            visible: field.found.length === 0
            Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.9; lineHeight: 1.15
            text: field.state_ === "looking" ? i18n("Looking…") : field.state_ === "none" ? i18n("No city with that name. Try another spelling.") : field.state_ === "offline" ? card.excuse("offline") : field.state_ === "busy" ? i18n("The weather service is busy. Try again in a few minutes.")
                : i18n("The weather comes from open-meteo.com. What you type here is sent there to find your city, and nothing before that.")
        }
        Item { visible: field.found.length === 0; Layout.fillHeight: true }
        Row {
            visible: card.choosing
            spacing: 8
            PC3.Button { text: i18n("Cancel"); onClicked: card.choosing = false }
            PC3.Button { text: i18n("Turn off the weather"); onClicked: { card.weather.forget(); card.choosing = false } }
        }
    }
    function take(place) { weather.choose(place); field.text = ""; choosing = false }
    onChoosingChanged: if (choosing) field.forceActiveFocus()
}
