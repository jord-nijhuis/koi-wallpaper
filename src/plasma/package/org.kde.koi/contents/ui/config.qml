import QtQuick
import QtQuick.Controls as QQC2
import org.kde.kirigami as Kirigami

Kirigami.FormLayout {
    id: root
    twinFormLayouts: parentLayout

    property alias cfg_Grid: gridSpin.value
    property alias cfg_Fps: fpsSpin.value
    property alias cfg_Seed: seedSpin.value
    property alias cfg_Cursor: cursorCheck.checked

    QQC2.SpinBox {
        id: gridSpin
        from: 32
        to: 512
        Kirigami.FormData.label: "Simulation grid:"
    }
    QQC2.SpinBox {
        id: fpsSpin
        from: 10
        to: 120
        Kirigami.FormData.label: "Frame rate:"
    }
    QQC2.SpinBox {
        id: seedSpin
        from: 0
        to: 2147483647
        Kirigami.FormData.label: "Seed:"
    }
    QQC2.CheckBox {
        id: cursorCheck
        text: "Cursor interaction"
        Kirigami.FormData.label: "Cursor:"
    }
}
