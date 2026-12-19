import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Effects

Dialog {
    id: root

    property string text: ""
    property int fadeDurationMs: 200
    property int textAlignment: Text.AlignHCenter

    parent: Overlay.overlay
    anchors.centerIn: parent

    width: parent ? Math.min(560, parent.width - 40) : 520
    padding: 10

    modal: true
    closePolicy: Popup.NoAutoClose

    background: StyledBackground {
        radius: 5

        // Outer Shadow
        layer.enabled: true
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowColor: "black"
            shadowOpacity: 0.25
            shadowBlur: 0.4
            shadowHorizontalOffset: 4
            shadowVerticalOffset: 4
        }
    }

    header: Text {
        text: root.title
        color: "white"
        font.pixelSize: 20
        font.bold: true
        horizontalAlignment: TextInput.AlignHCenter
        padding: root.padding
    }

    contentItem: Flickable {
        id: contentFlick
        implicitHeight: Math.min(dialogText.implicitHeight, 360)
        contentHeight: dialogText.implicitHeight
        contentWidth: width
        clip: true
        interactive: contentHeight > height

        ScrollBar.vertical: CustomScrollBar {
            policy: contentFlick.contentHeight > contentFlick.height ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
        }

        Text {
            id: dialogText
            width: parent.width - (contentFlick.contentHeight > contentFlick.height ? 18 : 0)
            leftPadding: 10
            rightPadding: 10

            text: root.text
            color: "white"
            font.pixelSize: 14
            wrapMode: Text.Wrap
            horizontalAlignment: root.textAlignment

            Accessible.name: root.text
            Accessible.focusable: true
        }
    }

    footer: DialogButtonBox {
        id: buttons
        standardButtons: root.standardButtons

        height: 50
        padding: root.padding
        spacing: 10
        background: null

        delegate: CustomButton {
            implicitHeight: parent.height
            backgroundColour: "#A16583"
        }
    }

    enter: Transition {
        NumberAnimation {
            property: "opacity"
            from: 0.0
            to: 1.0
            duration: root.fadeDurationMs
        }
    }

    exit: Transition {
        NumberAnimation {
            property: "opacity"
            from: 1.0
            to: 0.0
            duration: root.fadeDurationMs
        }
    }

    Overlay.modal: Rectangle {
        color: Qt.alpha("#000000", 0.4)

        Behavior on opacity {
            NumberAnimation {
                duration: root.fadeDurationMs
            }
        }
    }

    onOpened: {
        dialogText.forceActiveFocus()
    }

    onClosed: {
        root.destroy()
    }
}