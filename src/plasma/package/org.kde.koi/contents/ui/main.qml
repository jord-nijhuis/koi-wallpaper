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
        squareOnly: root.configuration.SquareOnly === true
        squareSize: root.configuration.SquareSize || 480
        squareBackground: root.configuration.SquareBackground || "#000000"
    }

    Timer {
        interval: Math.max(1, Math.round(1000 / Math.max(1, root.configuration.Fps || 30)))
        running: true
        repeat: true
        onTriggered: koi.refresh()
    }
}
