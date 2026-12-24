import QtQuick 2.6
import Sailfish.Silica 1.0
import "../components"

Page {
    id: page
    readonly property bool suppressMiniPlayer: true
    property string displayedArtworkKey: ""
    allowedOrientations: Orientation.All

    function syncVisibleArtwork() {
        if (Qt.application.active && page.status !== PageStatus.Inactive) {
            displayedArtworkKey = appController.playerModel.activeArtworkKey
        }
    }

    onStatusChanged: syncVisibleArtwork()
    Component.onCompleted: syncVisibleArtwork()

    Connections {
        target: Qt.application
        onActiveChanged: page.syncVisibleArtwork()
    }
    Connections {
        target: appController.playerModel
        onActiveMediaChanged: page.syncVisibleArtwork()
    }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: mainColumn.height + Theme.paddingLarge

        PullDownMenu {
            MenuItem {
                text: qsTr("Switch Player")
                onClicked: pageStack.push(Qt.resolvedUrl("../components/PlayerPickerPage.qml"))
            }
            MenuItem {
                text: qsTr("View Queue (%1)").arg(appController.playerModel.activeQueueCount)
                onClicked: pageStack.push(Qt.resolvedUrl("QueuePage.qml"))
            }
        }

        Column {
            id: mainColumn
            width: page.width
            spacing: page.isLandscape ? Theme.paddingSmall : Theme.paddingMedium

            PageHeader {
                id: pageHeader
                title: appController.playerModel.activePlayerName.length > 0
                       ? appController.playerModel.activePlayerName
                       : qsTr("Now Playing")
            }

            Grid {
                id: layoutGrid
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                columns: page.isLandscape ? 2 : 1
                spacing: Theme.paddingLarge

                readonly property real artSize: page.isLandscape
                    ? Math.max(Theme.itemSizeLarge,
                               Math.min(page.height - pageHeader.height - 2 * Theme.paddingLarge,
                                        page.width * 0.40))
                    : Math.max(Theme.itemSizeLarge,
                               Math.min(layoutGrid.width,
                                        page.height * 0.38,
                                        Theme.itemSizeHuge * 3.2))

                Item {
                    width: page.isLandscape ? layoutGrid.artSize : layoutGrid.width
                    height: layoutGrid.artSize

                    Rectangle {
                        anchors.centerIn: parent
                        width: layoutGrid.artSize
                        height: layoutGrid.artSize
                        radius: Theme.paddingSmall
                        color: Theme.rgba(Theme.highlightBackgroundColor, 0.14)
                        clip: true

                        Image {
                            id: artImage
                            anchors.fill: parent
                            source: page.displayedArtworkKey.length > 0
                                    ? appController.artworkImageSource(page.displayedArtworkKey)
                                    : ""
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                        }

                        Icon {
                            anchors.centerIn: parent
                            visible: artImage.status !== Image.Ready
                            source: "image://theme/icon-m-music"
                            width: Theme.iconSizeLarge * 1.5
                            height: Theme.iconSizeLarge * 1.5
                        }
                    }
                }

                Column {
                    width: page.isLandscape
                           ? (layoutGrid.width - layoutGrid.artSize - layoutGrid.spacing)
                           : layoutGrid.width
                    spacing: page.isLandscape ? Theme.paddingSmall : Theme.paddingMedium

                    // Track Metadata
                    Column {
                        width: parent.width
                        spacing: Theme.paddingSmall / 2

                        Label {
                            width: parent.width
                            horizontalAlignment: page.isLandscape ? Text.AlignLeft : Text.AlignHCenter
                            text: appController.playerModel.activeTitle.length > 0
                                  ? appController.playerModel.activeTitle
                                  : qsTr("Nothing Playing")
                            font.pixelSize: Theme.fontSizeLarge
                            color: Theme.primaryColor
                            wrapMode: Text.Wrap
                            maximumLineCount: 2
                            truncationMode: TruncationMode.Fade
                        }

                        Label {
                            width: parent.width
                            horizontalAlignment: page.isLandscape ? Text.AlignLeft : Text.AlignHCenter
                            visible: text.length > 0
                            text: appController.playerModel.activeArtist
                            font.pixelSize: Theme.fontSizeMedium
                            color: Theme.highlightColor
                            truncationMode: TruncationMode.Fade
                        }

                        Label {
                            width: parent.width
                            horizontalAlignment: page.isLandscape ? Text.AlignLeft : Text.AlignHCenter
                            visible: text.length > 0
                            text: appController.playerModel.activeAlbum
                            font.pixelSize: Theme.fontSizeSmall
                            color: Theme.secondaryColor
                            truncationMode: TruncationMode.Fade
                        }

                        Label {
                            width: parent.width
                            horizontalAlignment: page.isLandscape ? Text.AlignLeft : Text.AlignHCenter
                            visible: text.length > 0
                            text: appController.playerModel.activeAudioBadge
                            font.pixelSize: Theme.fontSizeExtraSmall
                            color: Theme.secondaryHighlightColor
                        }
                    }

                    // Seek Slider
                    Column {
                        width: parent.width

                        Slider {
                            id: seekSlider
                            width: parent.width
                            enabled: appController.playerModel.activeDuration > 0
                            minimumValue: 0
                            maximumValue: Math.max(1, appController.playerModel.activeDuration)
                            stepSize: 1
                            handleVisible: enabled

                            Binding {
                                target: seekSlider
                                property: "value"
                                value: appController.playerModel.activeElapsedTime
                                when: !seekSlider.pressed
                            }

                            onReleased: {
                                appController.playerModel.seek(value)
                            }
                        }

                        Row {
                            width: parent.width

                            Label {
                                width: parent.width / 2
                                text: appController.formatDuration(
                                          seekSlider.pressed
                                          ? seekSlider.value
                                          : appController.playerModel.activeElapsedTime) || qsTr("0:00")
                                font.pixelSize: Theme.fontSizeExtraSmall
                                color: Theme.secondaryColor
                            }

                            Label {
                                width: parent.width / 2
                                horizontalAlignment: Text.AlignRight
                                text: appController.formatDuration(appController.playerModel.activeDuration) || qsTr("0:00")
                                font.pixelSize: Theme.fontSizeExtraSmall
                                color: Theme.secondaryColor
                            }
                        }
                    }

                    // Transport Controls
                    Row {
                        anchors.horizontalCenter: parent.horizontalCenter
                        spacing: page.isLandscape ? Theme.paddingSmall : Theme.paddingMedium

                        IconButton {
                            anchors.verticalCenter: parent.verticalCenter
                            icon.source: "image://theme/icon-m-shuffle"
                            highlighted: appController.playerModel.activeShuffle
                            opacity: appController.playerModel.activeShuffle ? 1.0 : 0.45
                            onClicked: appController.playerModel.toggleShuffle()
                        }

                        IconButton {
                            anchors.verticalCenter: parent.verticalCenter
                            icon.source: "image://theme/icon-m-previous"
                            onClicked: appController.playerModel.previousTrack()
                        }

                        IconButton {
                            anchors.verticalCenter: parent.verticalCenter
                            icon.source: appController.playerModel.activeIsPlaying
                                         ? "image://theme/icon-m-pause"
                                         : "image://theme/icon-m-play"
                            icon.width: Theme.iconSizeLarge
                            icon.height: Theme.iconSizeLarge
                            onClicked: appController.playerModel.playPause()
                        }

                        IconButton {
                            anchors.verticalCenter: parent.verticalCenter
                            icon.source: "image://theme/icon-m-next"
                            onClicked: appController.playerModel.nextTrack()
                        }

                        IconButton {
                            anchors.verticalCenter: parent.verticalCenter
                            icon.source: "image://theme/icon-m-repeat"
                            highlighted: appController.playerModel.activeRepeatMode !== "off"
                            opacity: appController.playerModel.activeRepeatMode !== "off" ? 1.0 : 0.45
                            onClicked: appController.playerModel.cycleRepeat()

                            Label {
                                anchors {
                                    right: parent.right
                                    bottom: parent.bottom
                                    rightMargin: Theme.paddingSmall / 2
                                    bottomMargin: Theme.paddingSmall / 2
                                }
                                visible: appController.playerModel.activeRepeatMode === "one"
                                text: "1"
                                font.pixelSize: Theme.fontSizeTiny
                                font.bold: true
                                color: Theme.highlightColor
                            }
                        }
                    }

                    // Volume Control
                    VolumeSliderRow {
                        width: parent.width
                        visible: appController.playerModel.hasActivePlayer
                        playerId: appController.playerModel.activePlayerId
                        volumeLevel: appController.playerModel.activeVolume
                        volumeMuted: appController.playerModel.activeMuted
                    }
                }
            }
        }

        VerticalScrollDecorator { }
    }
}
