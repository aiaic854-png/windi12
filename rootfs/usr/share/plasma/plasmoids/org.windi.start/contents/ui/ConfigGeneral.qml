import QtQuick
import QtQuick.Controls as QQC2
import org.kde.kirigami as Kirigami
import org.kde.kcmutils as KCM

KCM.SimpleKCM {
    property alias cfg_showSearch: search.checked
    property alias cfg_showTaskView: taskView.checked

    Kirigami.FormLayout {
        QQC2.CheckBox { id: search; Kirigami.FormData.label: i18n("Taskbar:"); text: i18n("Show search box") }
        QQC2.CheckBox { id: taskView; text: i18n("Show Task View button") }
    }
}
