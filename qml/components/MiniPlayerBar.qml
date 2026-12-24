import QtQuick 2.6
import Sailfish.Silica 1.0

DockedPanel {
    id: panel

    dock: Dock.Bottom
    width: parent.width
    height: Theme.itemSizeLarge
    background: null
    open: appController.connected
          && appController.playerModel.hasActiveMedia
          && !(pageStack.currentPage
               && (pageStack.currentPage.suppressMiniPlayer === true
                   || pageStack.currentPage.isDialog === true))

    function _raiseAbovePageStack() {
        // DockedPanel reparents itself into ApplicationWindow._rotatingItem, which
        // shares z: 1 before clippingItem (PageStack). Raise _rotatingItem above
        // clippingItem so the mini player always draws and handles input on top.
        if (typeof __silica_applicationwindow_instance !== "undefined"
                && __silica_applicationwindow_instance
                && parent === __silica_applicationwindow_instance._rotatingItem
                && parent.z < 2) {
            parent.z = 2
        }
    }

    property string displayedArtworkKey: ""

    function syncVisibleArtwork() {
        if (panel.open && Qt.application.active) {
            displayedArtworkKey = appController.playerModel.activeArtworkKey
        }
    }

    onOpenChanged: syncVisibleArtwork()
    onParentChanged: _raiseAbovePageStack()
    Component.onCompleted: {
        _raiseAbovePageStack()
        syncVisibleArtwork()
    }

    Connections {
        target: Qt.application
        onActiveChanged: panel.syncVisibleArtwork()
    }
    Connections {
        target: appController.playerModel
        onActiveMediaChanged: panel.syncVisibleArtwork()
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.rgba(Theme.highlightDimmerColor, 1.0)

        Rectangle {
            anchors.top: parent.top
            width: parent.width
            height: Math.max(1, Math.round(Theme.pixelRatio))
            color: Theme.rgba(Theme.highlightColor, 0.25)
        }

        Rectangle {
            anchors.top: parent.top
            anchors.left: parent.left
            height: Math.max(2, Math.round(2 * Theme.pixelRatio))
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
        onClicked: {
            if (!pageStack.busy
                    && !(pageStack.currentPage && pageStack.currentPage.suppressMiniPlayer === true)) {
                pageStack.push(Qt.resolvedUrl("../pages/NowPlayingPage.qml"))
            }
        }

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
                    source: panel.displayedArtworkKey.length > 0
                            ? appController.artworkImageSource(panel.displayedArtworkKey)
                            : ""
                    fillMode: Image.PreserveAspectCrop
                    asynchronous: true
                }

                Icon {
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
                        var artist = appController.playerModel.activeArtist
                        var player = appController.playerModel.activePlayerName
                        if (artist.length > 0 && player.length > 0) {
                            //: %1 is artist name, %2 is player name
                            return qsTr("%1 • %2").arg(artist).arg(player)
                        }
                        return artist.length > 0 ? artist : player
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
