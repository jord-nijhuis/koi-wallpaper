import QtQuick
import QtQuick.Controls as QQC2
import org.kde.kirigami as Kirigami
import org.kde.kquickcontrols as KQuickControls

Kirigami.FormLayout {
    id: root
    twinFormLayouts: parentLayout

    property alias cfg_Grid: gridSpin.value
    property alias cfg_Fps: fpsSpin.value
    property alias cfg_Seed: seedSpin.value
    property alias cfg_Cursor: cursorCheck.checked
    property alias cfg_SquareOnly: squareOnlyCheck.checked
    property alias cfg_SquareSize: squareSizeSpin.value
    property alias cfg_SquareBackground: squareBackgroundButton.color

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
    QQC2.CheckBox {
        id: squareOnlyCheck
        text: "Square only"
        Kirigami.FormData.label: "Layout:"
    }
    QQC2.SpinBox {
        id: squareSizeSpin
        from: 120
        to: 2160
        enabled: squareOnlyCheck.checked
        Kirigami.FormData.label: "Square size:"
    }
    KQuickControls.ColorButton {
        id: squareBackgroundButton
        enabled: squareOnlyCheck.checked
        dialogTitle: "Select Surround Color"
        Kirigami.FormData.label: "Surround color:"
    }
}
