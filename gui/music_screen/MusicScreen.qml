import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Rectangle {
    id: root

    radius: 10
    color: "transparent"

    function announceProgress() {
        root.Accessible.announce(_manager.music.progressSummary)
        periodicProgressAnnounceTimer.restart()
    }

    Shortcut {
        sequence: "Alt+P"
        context: Qt.WindowShortcut
        enabled: root.visible
        onActivated: root.announceProgress()
    }

    Connections {
        target: _manager.music

        function onProgressAnnouncementRequested(message) {
            if (!root.Window.active)
                return

            root.Accessible.announce(message)
            periodicProgressAnnounceTimer.restart()
        }
    }

    // Periodic progress announcement during long downloads while app is focused
    Timer {
        id: periodicProgressAnnounceTimer
        interval: 15000
        repeat: true
        running: _manager.music.isDownloading

        onTriggered: () => {
            if (!root.Window.active || !_manager.music.isDownloading)
                return

            root.Accessible.announce(_manager.music.progressSummary)
        }
    }

    Component {
        id: messageDialogComponent
        CustomMessageDialog {}
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 0

        spacing: 0

        // Header
        Item {
            Layout.minimumHeight: 40
            Layout.fillWidth: true

            // Background
            Rectangle {
                anchors.fill: parent

                // Qt 6.7+
                topLeftRadius: 10
                topRightRadius: 10
                
                color: Qt.alpha("#262626", 0.9)
            }
    
            // Items
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                anchors.topMargin: 6
                anchors.bottomMargin: 6

                spacing: 8

                // Download / Cancel
                CustomButton {
                    id: downloadButton

                    Layout.fillHeight: true

                    enabled: _manager.music.downloadButtonEnabled

                    text: _manager.music.downloadButtonText
                    font.pixelSize: 14
                    spacing: 5
                    radius: 8
                    backgroundColour: "#A16583"

                    iconSource: _manager.music.downloadButtonIcon
                    iconMargins: 15

                    onClicked: {
                        if (!_manager.music.downloadButtonCancels) {
                            _manager.music.DownloadButtonClicked()
                            return
                        }

                        const dialog = messageDialogComponent.createObject(root, {
                            title: "Cancel Download",
                            text: "Are you sure you want to cancel the download?",
                            standardButtons: Dialog.Yes | Dialog.No
                        })

                        dialog.onAccepted.connect(function() {
                            _manager.music.DownloadButtonClicked()
                        })
                        
                        dialog.open()
                    }
                }

                // Pause
                CustomButton {
                    Layout.fillHeight: true

                    text: _manager.music.playPauseButtonText
                    font.pixelSize: 14
                    spacing: 5
                    radius: 8
                    backgroundColour: "#A16583"

                    iconSource: _manager.music.playPauseButtonIcon
                    iconMargins: 15

                    onClicked: _manager.music.PlayPauseButtonClicked()
                }

                Text {
                    text: "Downloads Completed: " + _manager.music.downloadsCompleted + "/" + _manager.music.tracks.length + " (" + _manager.music.downloadErrors + " Error" + (_manager.music.downloadErrors === 1 ? "" : "s") + ")"
                    font.pixelSize: 14
                    color: "white"

                    leftPadding: 5

                    // Dont let announcements queue up incase multiple downloads finish at once
                    onTextChanged: {
                        if (_manager.music.isDownloading)
                            downloadsCompletedAnnounceTimer.restart()
                    }

                    Timer {
                        id: downloadsCompletedAnnounceTimer
                        interval: 1500
                        
                        onTriggered: () => {
                            // Only announce if the app is focused
                            if (!root.Window.active || !_manager.music.isDownloading)
                                return

                            root.announceProgress()
                        }
                    }
                }

                Item { Layout.fillWidth: true }

                CustomButton {
                    Layout.fillHeight: true

                    text: "Support Development"
                    font.pixelSize: 14
                    backgroundColour: "#A16583"
                    radius: 8

                    onClicked: {
                        const dialog = messageDialogComponent.createObject(root, {
                            title: "Support Original Creator",
                            text: "This is a community fork of Echolite, originally created by William Schack. Donations help support his work on Echolite.\n\nWould you like to donate to Echolite's original creator (William Schack) on Ko-fi?",
                            standardButtons: Dialog.Yes | Dialog.No
                        })

                        dialog.onAccepted.connect(function() {
                            Qt.openUrlExternally("https://ko-fi.com/williamschack")
                        })
                        
                        dialog.open()
                    }
                }
            }
        }

        // Main Area
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true

            bottomLeftRadius: 10
            bottomRightRadius: 10

            gradient: Gradient {
                GradientStop { position: 0.0; color: Qt.alpha("#373737", 0.8) }
                GradientStop { position: 1.0; color: Qt.alpha("#3D2B3F", 0.8) }
            }

            // Column Widths (Will be adjustable later)
            QtObject {
                id: columnWidthsObject
                property real number: 0.05
                property real title: 0.25
                property real album: 0.25
                property real sources: 0.15
                property real downloadStatus: 0.3
            }

            ColumnLayout {
                anchors.fill: parent

                spacing: 0

                // Progress Bar
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 5

                    color: Qt.alpha('#6a6a6a', 0.2)

                    Rectangle {
                        visible: _manager.music.tracks.length > 0

                        width: parent.width * _manager.music.overallProgress
                        height: parent.height

                        color: Qt.alpha('#4DFF36', 0.4)

                        Behavior on width {
                            NumberAnimation {
                                duration: 500
                                easing.type: Easing.InOutCubic
                            }
                        }
                    }
                }

                // Screen-reader accessible download progress summary banner (Alt+P to announce anytime)
                Control {
                    id: progressStatusBanner

                    Layout.fillWidth: true
                    Layout.minimumHeight: 34

                    leftPadding: 14
                    rightPadding: 14
                    topPadding: 6
                    bottomPadding: 6

                    focusPolicy: Qt.StrongFocus
                    activeFocusOnTab: true

                    Accessible.role: Accessible.StaticText
                    Accessible.name: _manager.music.progressSummary
                    Accessible.description: "Download progress status. Press Space or Alt+P to hear the latest progress."

                    Keys.onSpacePressed: root.announceProgress()
                    Keys.onReturnPressed: root.announceProgress()
                    Keys.onEnterPressed: root.announceProgress()

                    background: Rectangle {
                        color: Qt.alpha("#1f1f1f", 0.65)
                        border.color: "#4ec1ff"
                        border.width: progressStatusBanner.visualFocus ? 2 : 0
                    }

                    contentItem: Text {
                        text: _manager.music.progressSummary
                        color: "white"
                        font.pixelSize: 13
                        wrapMode: Text.WordWrap
                        verticalAlignment: Text.AlignVCenter
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            progressStatusBanner.forceActiveFocus()
                            root.announceProgress()
                        }
                    }
                }

                // Top Section
                Rectangle {
                    Layout.fillWidth: true
                    Layout.minimumHeight: 40

                    color: "transparent"

                    Row {
                        anchors.fill: parent
                        spacing: 0

                        // Number
                        Item {
                            width: parent.width * columnWidthsObject.number
                            height: parent.height
                            Text {
                                anchors.centerIn: parent
                                text: "#"
                                color: "white"
                                font.pixelSize: 14
                            }
                        }

                        // Title / Artist
                        Item {
                            width: parent.width * columnWidthsObject.title
                            height: parent.height
                            
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "Title"
                                color: "white"
                                font.pixelSize: 14
                            }
                        }

                        // Album
                        Item {
                            width: parent.width * columnWidthsObject.album
                            height: parent.height
                            
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "Album"
                                color: "white"
                                font.pixelSize: 14
                            }
                        }

                        // Sources
                        Item {
                            width: parent.width * columnWidthsObject.sources
                            height: parent.height
                            
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "Sources"
                                color: "white"
                                font.pixelSize: 14
                            }
                        }

                        // Download Status
                        Item {
                            width: parent.width * columnWidthsObject.downloadStatus
                            height: parent.height
                            
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "Download Status"
                                color: "white"
                                font.pixelSize: 14
                            }
                        }
                    }
                }

                // Tracks
                ListView {
                    id: trackList
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 0

                    model: _manager.music.tracks

                    property bool scrollBarActive: contentHeight > height

                    ScrollBar.vertical: CustomScrollBar {
                        policy: trackList.scrollBarActive ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
                    }

                    delegate: Track {
                        required property QtObject modelData
                        trackData: modelData
                        columnWidths: columnWidthsObject
                        width: ListView.view.width
                    }
                }
            }
        }
    }

    // Missing Dependencies Popup
    MissingDependenciesPopup {
        id: missingDependenciesPopup
        shown: !_manager.info.updates.allInstalled && (parent ? parent.visible : false)

        radius: parent.radius

        onShownChanged: {
            if (shown)
                return
                
            downloadButton.forceActiveFocus()
        }
    }

    // App Update Popup
    AppUpdatePopup {
        id: appUpdatePopup
        shown: (echoliteInfo && (echoliteInfo.updateAvailable || echoliteInfo.updating)) && !skippedForSession && !_manager.music.isDownloading && (parent ? parent.visible : false) && !missingDependenciesPopup.visible

        radius: parent.radius

        onShownChanged: {
            if (shown)
                return

            if (!dependencyUpdatesPopup.shown && !addTracksPopup.shown)
                downloadButton.forceActiveFocus()
        }
    }

    // Dependency Updates Popup
    DependencyUpdatesPopup {
        id: dependencyUpdatesPopup
        shown: (_manager.info.updates.anyDependencyUpdateAvailable || isUpdatingAny) && !skippedForSession && !_manager.music.isDownloading && (parent ? parent.visible : false) && !missingDependenciesPopup.visible && !appUpdatePopup.visible

        radius: parent.radius

        onShownChanged: {
            if (shown)
                return

            if (!addTracksPopup.shown)
                downloadButton.forceActiveFocus()
        }
    }

    // Add Tracks Popup
    AddTracksPopup {
        id: addTracksPopup
        shown: _manager.music.addTracksPopup.visible && (parent ? parent.visible : false) && !missingDependenciesPopup.visible && !appUpdatePopup.visible && !dependencyUpdatesPopup.visible
        
        radius: parent.radius

        onShownChanged: {
            if (shown)
                return

            downloadButton.forceActiveFocus()
        }
    }
}
