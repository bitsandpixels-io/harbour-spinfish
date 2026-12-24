import QtQuick 2.6
import Sailfish.Silica 1.0

CoverBackground {
    id: cover

    property string displayedArtworkKey: ""

    function syncVisibleArtwork() {
        if (cover.status === Cover.Active || cover.status === Cover.Activating) {
            displayedArtworkKey = appController.playerModel.activeArtworkKey
        }
    }

    onStatusChanged: syncVisibleArtwork()
    Component.onCompleted: syncVisibleArtwork()

    Connections {
        target: appController.playerModel
        onActiveMediaChanged: cover.syncVisibleArtwork()
    }

    Image {
        id: bgArt
        anchors.fill: parent
        source: cover.displayedArtworkKey.length > 0
                ? appController.artworkImageSource(cover.displayedArtworkKey)
                : ""
        fillMode: Image.PreserveAspectCrop
        opacity: 0.28
        asynchronous: true
    }

    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0.0; color: Theme.rgba(Theme.highlightDimmerColor, 0.35) }
            GradientStop { position: 1.0; color: Theme.rgba(Theme.highlightDimmerColor, 0.85) }
        }
    }

    Item {
        anchors {
            top: parent.top
            left: parent.left
            right: parent.right
            bottom: parent.bottom
            topMargin: Theme.paddingLarge
            leftMargin: Theme.paddingMedium
            rightMargin: Theme.paddingMedium
            bottomMargin: coverActions.enabled ? (Theme.itemSizeLarge + Theme.paddingMedium) : Theme.paddingLarge
        }

        Column {
            anchors.centerIn: parent
            width: parent.width
            spacing: Theme.paddingSmall

            Label {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: !appController.connected
                      ? qsTr("Disconnected")
                      : (appController.playerModel.hasActiveMedia
                         ? appController.playerModel.activeTitle
                         : qsTr("Spinfish"))
                color: Theme.primaryColor
                font.pixelSize: Theme.fontSizeMedium
                wrapMode: Text.Wrap
                maximumLineCount: 2
                truncationMode: TruncationMode.Fade
            }

            Label {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                visible: appController.connected && text.length > 0
                text: appController.playerModel.activeArtist
                color: Theme.highlightColor
                font.pixelSize: Theme.fontSizeSmall
                truncationMode: TruncationMode.Fade
            }

            Label {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                visible: text.length > 0
                text: appController.connected
                      ? appController.playerModel.activePlayerName
                      : qsTr("Tap to connect")
                color: Theme.secondaryColor
                font.pixelSize: Theme.fontSizeExtraSmall
                truncationMode: TruncationMode.Fade
            }
        }
    }

    CoverActionList {
        id: coverActions
        enabled: appController.connected && appController.playerModel.hasActivePlayer

        CoverAction {
            iconSource: appController.playerModel.activeIsPlaying
                        ? "image://theme/icon-cover-pause"
                        : "image://theme/icon-cover-play"
            onTriggered: appController.playerModel.playPause()
        }
        CoverAction {
            iconSource: "image://theme/icon-cover-next"
            onTriggered: appController.playerModel.nextTrack()
        }
    }
}
