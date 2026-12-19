import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Echolite.Info.Updates

OverlayPopup {
    id: root

    property bool skippedForSession: false

    readonly property DependencyInfo echoliteInfo: _manager.info.updates.GetDependency(DependencyInfo.Echolite)
    readonly property bool isUpdating: echoliteInfo ? echoliteInfo.updating : false

    onShownFocusItem: updateButton

    onShownChanged: {
        if (shown) {
            const latest = _manager.info.updates.latestAppVersion
            Accessible.announce("Echolite update " + (latest !== "" ? latest + " " : "") + "is available. Press Enter to download and install.")
        }
    }

    Component {
        id: messageDialogComponent
        CustomMessageDialog {}
    }

    Connections {
        target: root.echoliteInfo

        function onUpdateError(error) {
            if (!root.shown)
                return

            const dialog = messageDialogComponent.createObject(root, {
                title: "Echolite Update Failed",
                text: error,
                textAlignment: Text.AlignLeft,
                standardButtons: Dialog.Ok
            })
            dialog.open()
        }

        function onUpdateInfo(message) {
            if (!root.shown)
                return

            const dialog = messageDialogComponent.createObject(root, {
                title: "Echolite Update",
                text: message,
                textAlignment: Text.AlignLeft,
                standardButtons: Dialog.Ok
            })
            dialog.open()
        }
    }

    Column {
        width: parent.width
        spacing: 12

        Text {
            width: parent.width
            horizontalAlignment: Qt.AlignHCenter

            text: "Echolite Update Available"
            color: "white"
            font.bold: true
            font.pixelSize: 28
        }

        Text {
            width: parent.width
            horizontalAlignment: Qt.AlignHCenter
            wrapMode: Text.WordWrap

            text: {
                const current = root.echoliteInfo ? root.echoliteInfo.version : ""
                const latest = _manager.info.updates.latestAppVersion
                const platform = _manager.info.updates.platformInfo
                let msg = "A new version of Echolite is available"
                if (latest !== "")
                    msg += ": v" + latest
                if (current !== "")
                    msg += " (currently v" + current + ")"
                msg += "."
                if (platform !== "")
                    msg += "\n\nDetected platform: " + platform
                return msg
            }
            color: "white"
            font.pixelSize: 16
        }

        CustomButton {
            id: updateButton

            width: parent.width
            height: 40

            enabled: !root.isUpdating
            text: {
                if (root.isUpdating)
                    return (root.echoliteInfo && root.echoliteInfo.statusDetail !== "") ? root.echoliteInfo.statusDetail : "Updating Echolite..."
                return "Download & Install Update"
            }
            font.bold: true
            font.pixelSize: 16
            backgroundColour: "#9A607D"

            Accessible.name: text

            onClicked: {
                if (root.echoliteInfo)
                    root.echoliteInfo.DownloadUpdate()
            }
        }

        CustomButton {
            visible: !root.isUpdating
            width: parent.width
            height: 32

            text: "Not Now"
            font.bold: true
            font.pixelSize: 15
            backgroundColour: "#5A5A5A"

            Accessible.name: "Not Now"

            onClicked: {
                root.skippedForSession = true
            }
        }
    }
}
