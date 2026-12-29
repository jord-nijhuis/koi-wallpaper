import QtQuick
import org.kde.plasma.plasmoid
import "KoiBackend"

WallpaperItem {
    id: root

    KoiWallpaperItem {
        id: koi
        anchors.fill: parent
        grid: root.configuration.Grid || 128
        fps: root.configuration.Fps || 30
        seed: root.configuration.Seed || 0
        cursorEnabled: root.configuration.Cursor !== false
    }

    MouseArea {
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.NoButton
        enabled: root.configuration.Cursor !== false
        onEntered: koi.cursorMove(mouseX, mouseY)
        onPositionChanged: (mouse) => koi.cursorMove(mouse.x, mouse.y)
        onExited: koi.cursorLeave()
    }

    Timer {
        interval: Math.max(1, Math.round(1000 / Math.max(1, root.configuration.Fps || 30)))
        running: true
        repeat: true
        onTriggered: koi.refresh()
    }
}
