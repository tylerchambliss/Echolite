import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Effects
import Echolite.Info.Updates

OverlayPopup {
    id: root

    property bool skippedForSession: false
    property bool hadUpdateError: false

    readonly property DependencyInfo ffmpegInfo: _manager.info.updates.GetDependency(DependencyInfo.Ffmpeg)
    readonly property DependencyInfo ytdlpInfo: _manager.info.updates.GetDependency(DependencyInfo.Ytdlp)
    readonly property DependencyInfo qjsInfo: _manager.info.updates.GetDependency(DependencyInfo.Quickjs)

    readonly property bool isUpdatingAny: (ffmpegInfo && ffmpegInfo.updating) ||
                                          (ytdlpInfo && ytdlpInfo.updating) ||
                                          (qjsInfo && qjsInfo.updating)

    onShownFocusItem: updateButton

    onShownChanged: {
        if (shown) {
            Accessible.announce("Dependency updates are available. Press Enter to update all dependencies.")
        } else if (!_manager.info.updates.anyDependencyUpdateAvailable && !skippedForSession) {
            Accessible.announce("All dependency updates completed.")
        }
    }

    Component {
        id: messageDialogComponent
        CustomMessageDialog {}
    }

    function showUpdateError(depName, error) {
        hadUpdateError = true
        const dialog = messageDialogComponent.createObject(root, {
            title: depName + " Update Failed",
            text: error,
            standardButtons: Dialog.Ok
        })
        dialog.open()
    }

    Connections {
        target: root.ffmpegInfo
        function onUpdateError(error) { root.showUpdateError("FFmpeg", error) }
    }

    Connections {
        target: root.ytdlpInfo
        function onUpdateError(error) { root.showUpdateError("yt-dlp", error) }
    }

    Connections {
        target: root.qjsInfo
        function onUpdateError(error) { root.showUpdateError("QuickJS", error) }
    }

    Column {
        width: parent.width
        spacing: 10

        Text {
            width: parent.width
            horizontalAlignment: Qt.AlignHCenter

            text: "Dependency Updates Available"
            color: "white"
            font.bold: true
            font.pixelSize: 28
        }

        Text {
            width: parent.width
            horizontalAlignment: Qt.AlignHCenter
            wrapMode: Text.WordWrap

            text: "One or more dependencies have updates available. Please update them to keep downloads working properly."
            color: "white"
            font.pixelSize: 16
        }

        Column {
            width: parent.width
            spacing: 4

            Repeater {
                model: [root.ffmpegInfo, root.ytdlpInfo, root.qjsInfo]

                delegate: Item {
                    required property var modelData
                    readonly property bool needsRow: modelData && modelData.installed && !modelData.installedOnSystem && (modelData.updateAvailable || modelData.updating)
                    visible: needsRow
                    width: parent.width
                    height: needsRow ? 46 : 0

                    readonly property string statusText: {
                        if (!modelData) return ""
                        if (modelData.updating) return "Updating..."
                        if (modelData.updateAvailable) return "Update Available"
                        return "Up To Date"
                    }

                    readonly property color statusColor: {
                        if (!modelData) return "white"
                        if (modelData.updating) return "#78d0ff"
                        if (modelData.updateAvailable) return "#ffca78"
                        return "#9EFFA5"
                    }

                    Accessible.role: Accessible.StaticText
                    Accessible.name: modelData ? (modelData.name + ": " + statusText) : ""

                    RowLayout {
                        anchors.fill: parent
                        spacing: 10

                        Image {
                            Layout.preferredHeight: 30
                            Layout.preferredWidth: 30
                            source: modelData ? modelData.iconSource : ""
                            sourceSize.width: width
                            sourceSize.height: height
                        }

                        Text {
                            text: modelData ? modelData.name : ""
                            color: "white"
                            font.pixelSize: 20
                            font.bold: true
                            verticalAlignment: Text.AlignVCenter
                        }

                        Item { Layout.fillWidth: true }

                        Text {
                            text: statusText
                            color: statusColor
                            font.pixelSize: 18
                            font.italic: true
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
            }
        }

        CustomButton {
            id: updateButton

            width: parent.width
            height: 40

            enabled: !root.isUpdatingAny
            text: root.isUpdatingAny ? "Updating Dependencies..." : "Update All"
            font.bold: true
            font.pixelSize: 16
            backgroundColour: "#9A607D"

            Accessible.name: text

            onClicked: {
                if (root.ffmpegInfo && root.ffmpegInfo.installed && !root.ffmpegInfo.installedOnSystem && root.ffmpegInfo.updateAvailable)
                    root.ffmpegInfo.DownloadUpdate()

                if (root.ytdlpInfo && root.ytdlpInfo.installed && !root.ytdlpInfo.installedOnSystem && root.ytdlpInfo.updateAvailable)
                    root.ytdlpInfo.DownloadUpdate()

                if (root.qjsInfo && root.qjsInfo.installed && !root.qjsInfo.installedOnSystem && root.qjsInfo.updateAvailable)
                    root.qjsInfo.DownloadUpdate()
            }
        }

        CustomButton {
            visible: root.hadUpdateError && !root.isUpdatingAny
            width: parent.width
            height: 32

            text: "Continue Anyway"
            font.bold: true
            font.pixelSize: 15
            backgroundColour: "#5A5A5A"

            Accessible.name: "Continue Anyway"

            onClicked: {
                root.skippedForSession = true
            }
        }
    }
}
