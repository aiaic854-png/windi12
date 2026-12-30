import QtQuick
import QtQuick.Layouts
import org.kde.plasma.components as PC3
import org.kde.plasma.private.volume as Volume

SubPage {
    id: page
    title: i18n("Sound")
    switchable: false
    settingsPage: "kcm_pulseaudio"; settingsText: i18n("More sound settings")
    readonly property real full: Volume.PulseAudio.NormalVolume

    component Heading: PC3.Label { font { pixelSize: 11; weight: Font.DemiBold } opacity: 0.65; Layout.leftMargin: 12; Layout.topMargin: 8; Layout.bottomMargin: 2 }
    component Choice: ListRow {
        required property var model
        visible: model.Name !== "auto_null"
        title: model.Description || model.Name
        on: model.Default
        status: on ? i18n("In use") : ""
        onClicked: model.PulseObject.default = true
    }

    Heading { text: i18n("Play sound on") }
    Repeater {
        id: outputs
        property int real: 0
        model: Volume.SinkModel {}
        delegate: Choice {
            icon: /head(set|phone)|bluez/i.test(model.Name + model.Description) ? "audio-headphones-symbolic" : "audio-speakers-symbolic"
            Component.onCompleted: if (visible) outputs.real++
            Component.onDestruction: if (visible) outputs.real--
        }
    }
    PC3.Label { visible: outputs.real === 0; text: i18n("No speakers or headphones found"); opacity: 0.7; Layout.leftMargin: 12 }
    Heading { text: i18n("Microphone"); visible: inputs.real > 0 }
    Repeater {
        id: inputs
        property int real: 0
        model: Volume.SourceModel {}
        delegate: Choice {
            icon: "audio-input-microphone-symbolic"
            visible: model.Name !== "auto_null" && !/\.monitor$/.test(model.Name)
            Component.onCompleted: if (visible) inputs.real++
            Component.onDestruction: if (visible) inputs.real--
        }
    }
    Heading { text: i18n("Volume of each app"); visible: apps.count > 0 }
    Repeater {
        id: apps
        model: Volume.SinkInputModel {}
        delegate: ColumnLayout {
            id: app
            required property var model
            visible: !(model.VirtualStream ?? false)
            Layout.fillWidth: true; Layout.leftMargin: 12
            spacing: 0
            PC3.Label { text: app.model.Client?.properties["application.name"] ?? app.model.Client?.name ?? app.model.Name; textFormat: Text.PlainText; font { pixelSize: 12; capitalization: Font.Capitalize } elide: Text.ElideRight; Layout.fillWidth: true }
            SliderRow {
                icon: app.model.Muted ? "audio-volume-muted-symbolic" : "audio-volume-high-symbolic"
                label: i18n("Volume")
                value: app.model.Volume / page.full; dimmed: app.model.Muted
                onMoved: v => { app.model.PulseObject.volume = Math.round(v * page.full); app.model.PulseObject.muted = v <= 0 }
                onIconClicked: app.model.PulseObject.muted = !app.model.PulseObject.muted
            }
        }
    }
}
