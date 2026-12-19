import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
 
Rectangle {
    id: root

    required property QtObject trackData
    required property QtObject columnWidths
    property string progressBarColour: Qt.alpha('#4DFF36', 0.4)

    height: 40
    color: "transparent"

    Accessible.role: Accessible.ListItem
    Accessible.name: "Track " + root.trackData.trackNumber + ": " + root.trackData.name + (root.trackData.artistNames !== "" ? " by " + root.trackData.artistNames : "") + ", " + Math.round(root.trackData.progress * 100) + " percent, " + root.trackData.status

    Component {
        id: errorDialogComponent
        CustomMessageDialog {
            id: errDialog
            textAlignment: Text.AlignLeft
            standardButtons: Dialog.Ok

            property string copyText: ""

            footer: Item {
                implicitHeight: 56

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    anchors.topMargin: 6
                    anchors.bottomMargin: 10
                    spacing: 10

                    CustomButton {
                        Layout.fillHeight: true
                        text: "Copy Error"
                        backgroundColour: "#6E5A7A"
                        onClicked: _manager.music.CopyToClipboard(errDialog.copyText)
                        Accessible.name: "Copy Error Details"
                    }

                    CustomButton {
                        Layout.fillHeight: true
                        text: "Open Logs Folder"
                        backgroundColour: "#6E5A7A"
                        onClicked: _manager.music.OpenLogsFolder()
                        Accessible.name: "Open Logs Folder"
                    }

                    Item { Layout.fillWidth: true }

                    CustomButton {
                        Layout.fillHeight: true
                        text: "OK"
                        backgroundColour: "#A16583"
                        onClicked: errDialog.accept()
                        Accessible.name: "OK"
                    }
                }
            }
        }
    }

    function openErrorDialog() {
        if (!root.trackData.failed)
            return

        const details = root.trackData.name +
            (root.trackData.artistNames !== "" ? (" — " + root.trackData.artistNames) : "") +
            "\n\n" + root.trackData.errorDetails
        const dialog = errorDialogComponent.createObject(root, {
            title: "Download Failed",
            text: details,
            copyText: details
        })
        dialog.open()
    }

    // Progress Gradient
    Rectangle {
        width: parent.width * root.trackData.progress
        height: parent.height

        visible: root.trackData.progress > 0 && root.trackData.progress < 1
        color: root.progressBarColour

        Behavior on width {
            NumberAnimation {
                duration: 500
                easing.type: Easing.InOutCubic
            }
        }
    }

    Row {
        anchors.fill: parent
        spacing: 0

        // Number
        Item {
            width: parent.width * root.columnWidths.number
            height: parent.height
            Text {
                anchors.centerIn: parent
                text: root.trackData.trackNumber
                color: "white"
                font.pixelSize: 12
            }
        }

        // Title / Artist
        Item {
            width: parent.width * root.columnWidths.title
            height: parent.height

            RowLayout {
                width: parent.width
                height: parent.height

                Layout.alignment: Qt.AlignHCenter

                spacing: 10

                // TODO: Fix error "Corrupt JPEG data: premature end of data segment"

                // Cover Art
                Item {
                    Layout.preferredWidth: 30
                    Layout.preferredHeight: 30
                    Layout.alignment: Qt.AlignVCenter

                    // Loaded
                    RoundedImage {
                        anchors.fill: parent
                        visible: root.trackData.coverArtUrl !== ""

                        radius: 6
                        source: root.trackData.coverArtUrl
                        sourceSize.width: width * 2
                        sourceSize.height: height * 2
                        asynchronous: true
                        fillMode: Image.PreserveAspectCrop
                    }

                    // Loading
                    Item {
                        anchors.fill: parent
                        visible: root.trackData.coverArtUrl === ""

                        Rectangle {
                            anchors.fill: parent

                            radius: 6
                            color: "#656565"
                        }

                        LoadingStatus {
                            isLoading: parent.visible
                            indicatorSize: 20
                        }
                    }
                }

                Column {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter

                    spacing: 2

                    // Title
                    Text {
                        width: parent.width
                        height: parent.height / 2
                        rightPadding: 20
                        text: root.trackData.name
                        color: "white"
                        font.pixelSize: 14
                        elide: Text.ElideRight
                    }

                    Row {
                        width: parent.width
                        height: artistText.height

                        spacing: 5

                        // Explicit
                        Image {
                            visible: root.trackData.explicit
                            width: parent.height - 7
                            height: width
                            anchors.verticalCenter: parent.verticalCenter

                            source: "qrc:/icons/ui/Explicit.svg"
                            sourceSize.width: width
                            sourceSize.height: height
                            smooth: true
                        }

                        // Artist
                        Text {
                            id: artistText
                            width: parent.width
                            anchors.verticalCenter: parent.verticalCenter
                            rightPadding: 20
                            text: root.trackData.artistNames
                            color: "white"
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }

        // Album
        Item {
            width: parent.width * root.columnWidths.album
            height: parent.height
            Text {
                width: parent.width
                anchors.verticalCenter: parent.verticalCenter
                rightPadding: 20

                text: root.trackData.albumName
                color: "white"
                font.pixelSize: 14
                elide: Text.ElideRight
            }
        }

        // Sources
        Item {
            width: parent.width * root.columnWidths.sources
            height: parent.height

            Row {
                anchors.verticalCenter: parent.verticalCenter
                spacing: 10

                Repeater {
                    model: root.trackData.sources

                    Image {
                        required property var modelData

                        width: 16
                        height: width
                    
                        source: modelData.iconSource
                        sourceSize.width: width
                        sourceSize.height: height

                        MouseArea {
                            anchors.fill: parent

                            onPressed: {
                                Qt.openUrlExternally(modelData.link)
                                sourceTooltip.close()
                            }
                        }

                        HoverTooltip {
                            id: sourceTooltip
                            text: modelData.link
                            markdownText: false
                        }
                    }
                }
            }
        }

        // Download Status
        Item {
            id: statusItem
            width: parent.width * root.columnWidths.downloadStatus
            height: parent.height
            activeFocusOnTab: root.trackData.failed

            Keys.onReturnPressed: root.openErrorDialog()
            Keys.onEnterPressed: root.openErrorDialog()
            Keys.onSpacePressed: root.openErrorDialog()

            Text {
                width: parent.width
                anchors.verticalCenter: parent.verticalCenter
                rightPadding: 20

                text: root.trackData.status
                color: root.trackData.failed ? "#ff9e9e" : "white"
                font.pixelSize: 14
                elide: Text.ElideRight
            }

            MouseArea {
                anchors.fill: parent
                enabled: root.trackData.failed
                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                onClicked: root.openErrorDialog()
            }

            HoverTooltip {
                enabled: root.trackData.failed
                markdownText: false
                maxWidth: 500
                text: root.trackData.errorDetails + "\n\n(Click for full details & copy)"
            }
        }
    }

    // Happens first time the track comes into view
    Component.onCompleted: {
        if (trackData.coverArtUrl != "")
            return
        
        trackData.LoadCoverArt()
    }
}
