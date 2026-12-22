import QtQuick 2.6
import Sailfish.Silica 1.0

DockedPanel {
    id: panel

    dock: Dock.Bottom
    width: parent.width
    height: Theme.itemSizeLarge
    open: appController.connected && appController.playerModel.hasActiveMedia

    Rectangle {
        anchors.fill: parent
        color: Theme.rgba(Theme.highlightDimmerColor, 0.94)

        Rectangle {
            anchors.top: parent.top
            width: parent.width
            height: 1
            color: Theme.rgba(Theme.highlightColor, 0.25)
        }

        Rectangle {
            anchors.top: parent.top
            anchors.left: parent.left
            height: 2
            width: appController.playerModel.activeDuration > 0
                   ? parent.width * Math.min(1.0, Math.max(0.0,
                         appController.playerModel.activeElapsedTime / appController.playerModel.activeDuration))
                   : 0
            color: Theme.highlightColor
        }
    }

    BackgroundItem {
        anchors {
            left: parent.left
            right: controlsRow.left
            top: parent.top
            bottom: parent.bottom
        }
        onClicked: pageStack.push(Qt.resolvedUrl("../pages/NowPlayingPage.qml"))

        Row {
            anchors {
                fill: parent
                leftMargin: Theme.horizontalPageMargin
                rightMargin: Theme.paddingSmall
            }
            spacing: Theme.paddingMedium

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: Theme.itemSizeSmall
                height: Theme.itemSizeSmall
                color: Theme.rgba(Theme.highlightBackgroundColor, 0.15)
                clip: true

                Image {
                    id: artImg
                    anchors.fill: parent
                    source: appController.playerModel.activeArtworkKey.length > 0
                            ? appController.artworkImageSource(appController.playerModel.activeArtworkKey)
                            : ""
                    fillMode: Image.PreserveAspectCrop
                    asynchronous: true
                }

                Image {
                    anchors.centerIn: parent
                    visible: artImg.status !== Image.Ready
                    source: "image://theme/icon-m-music"
                    width: Theme.iconSizeSmallPlus
                    height: Theme.iconSizeSmallPlus
                }
            }

            Column {
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width - Theme.itemSizeSmall - Theme.paddingMedium

                Label {
                    width: parent.width
                    text: appController.playerModel.activeTitle.length > 0
                          ? appController.playerModel.activeTitle
                          : qsTr("Nothing playing")
                    font.pixelSize: Theme.fontSizeSmall
                    color: Theme.primaryColor
                    truncationMode: TruncationMode.Fade
                }

                Label {
                    width: parent.width
                    text: {
                        var parts = []
                        if (appController.playerModel.activeArtist.length > 0) {
                            parts.push(appController.playerModel.activeArtist)
                        }
                        if (appController.playerModel.activePlayerName.length > 0) {
                            parts.push(appController.playerModel.activePlayerName)
                        }
                        return parts.join(" • ")
                    }
                    font.pixelSize: Theme.fontSizeExtraSmall
                    color: Theme.secondaryColor
                    truncationMode: TruncationMode.Fade
                }
            }
        }
    }

    Row {
        id: controlsRow
        anchors {
            right: parent.right
            rightMargin: Theme.paddingSmall
            verticalCenter: parent.verticalCenter
        }
        spacing: 0

        IconButton {
            icon.source: appController.playerModel.activeIsPlaying
                         ? "image://theme/icon-m-pause"
                         : "image://theme/icon-m-play"
            onClicked: appController.playerModel.playPause()
        }

        IconButton {
            icon.source: "image://theme/icon-m-next"
            onClicked: appController.playerModel.nextTrack()
        }
    }
}
