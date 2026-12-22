import QtQuick 2.6
import Sailfish.Silica 1.0
import harbour.musicassistant 1.0
import "../components"

Page {
    id: page
    allowedOrientations: Orientation.All

    property string itemId: ""
    property string mediaType: ""
    property string provider: ""
    property string uri: ""
    property string title: ""
    property string subtitle: ""
    property string imageUrl: ""

    MediaDetailModel {
        id: detailModel
        client: appController.maClient
        itemId: page.itemId
        mediaType: page.mediaType
        provider: page.provider
        uri: page.uri
    }

    readonly property var effectiveItem: detailModel.item
    readonly property string effectiveTitle: effectiveItem.name || page.title
    readonly property string effectiveSubtitle: effectiveItem.subtitle || page.subtitle
    readonly property string effectiveImage: effectiveItem.imageUrl || page.imageUrl
    readonly property string effectiveUri: effectiveItem.uri || page.uri
    readonly property bool effectiveFavorite: !!effectiveItem.favorite
    readonly property real coverSize: Math.min(Theme.itemSizeHuge, Math.round(page.width * 0.28))

    SilicaFlickable {
        anchors.fill: parent
        anchors.bottomMargin: appWindow.miniPlayerHeight
        clip: true
        contentHeight: column.height + Theme.paddingLarge

        PullDownMenu {
            visible: page.effectiveUri.length > 0
            MenuItem {
                text: qsTr("Play Now")
                onClicked: appController.playerModel.playMedia(page.effectiveUri, "play")
            }
            MenuItem {
                text: qsTr("Replace Queue")
                onClicked: appController.playerModel.playMedia(page.effectiveUri, "replace")
            }
            MenuItem {
                text: qsTr("Add to Queue")
                onClicked: appController.playerModel.playMedia(page.effectiveUri, "add")
            }
            MenuItem {
                text: qsTr("Start Radio")
                onClicked: appController.playerModel.playMedia(page.effectiveUri, "replace", true)
            }
        }

        Column {
            id: column
            width: page.width
            spacing: Theme.paddingMedium

            PageHeader {
                title: page.effectiveTitle
            }

            Row {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                spacing: Theme.paddingLarge

                Rectangle {
                    width: page.coverSize
                    height: page.coverSize
                    radius: page.mediaType === "artist" ? width / 2 : Theme.paddingSmall
                    color: Theme.rgba(Theme.highlightBackgroundColor, 0.15)
                    clip: true

                    Image {
                        id: coverImg
                        anchors.fill: parent
                        source: page.effectiveImage.length > 0
                                ? appController.artworkImageSource(page.effectiveImage)
                                : ""
                        fillMode: Image.PreserveAspectCrop
                        asynchronous: true
                    }
                    Icon {
                        anchors.centerIn: parent
                        visible: coverImg.status !== Image.Ready
                        source: "image://theme/icon-m-music"
                        width: Theme.iconSizeLarge
                        height: Theme.iconSizeLarge
                    }
                }

                Column {
                    width: parent.width - page.coverSize - Theme.paddingLarge
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.paddingSmall

                    Label {
                        width: parent.width
                        text: page.effectiveTitle
                        font.pixelSize: Theme.fontSizeLarge
                        color: Theme.primaryColor
                        wrapMode: Text.Wrap
                        maximumLineCount: 2
                        truncationMode: TruncationMode.Fade
                    }

                    Label {
                        width: parent.width
                        visible: text.length > 0
                        text: page.effectiveSubtitle
                        font.pixelSize: Theme.fontSizeSmall
                        color: Theme.secondaryColor
                        wrapMode: Text.Wrap
                        maximumLineCount: 2
                    }

                    Flow {
                        width: parent.width
                        spacing: Theme.paddingMedium

                        IconButton {
                            visible: page.effectiveUri.length > 0
                            icon.source: "image://theme/icon-m-play"
                            onClicked: appController.playerModel.playMedia(page.effectiveUri, "play")
                        }

                        IconButton {
                            visible: page.effectiveUri.length > 0
                            icon.source: "image://theme/icon-m-add"
                            onClicked: appController.playerModel.playMedia(page.effectiveUri, "add")
                        }

                        IconButton {
                            visible: page.effectiveUri.length > 0
                            icon.source: page.effectiveFavorite
                                         ? "image://theme/icon-m-favorite-selected"
                                         : "image://theme/icon-m-favorite"
                            onClicked: appController.toggleFavorite(
                                           page.effectiveUri,
                                           effectiveItem.mediaType || page.mediaType,
                                           effectiveItem.libraryItemId || "",
                                           effectiveItem.itemId || page.itemId,
                                           page.effectiveFavorite)
                        }
                    }
                }
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                visible: (effectiveItem.description || "").length > 0
                text: effectiveItem.description || ""
                font.pixelSize: Theme.fontSizeExtraSmall
                color: Theme.secondaryColor
                wrapMode: Text.Wrap
                maximumLineCount: 4
                truncationMode: TruncationMode.Fade
            }

            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                size: BusyIndicatorSize.Medium
                running: detailModel.loading
                visible: running
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                visible: detailModel.errorText.length > 0
                wrapMode: Text.Wrap
                color: Theme.errorColor
                font.pixelSize: Theme.fontSizeSmall
                text: detailModel.errorText
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: detailModel.errorText.length > 0 && !detailModel.loading
                text: qsTr("Retry")
                onClicked: detailModel.reload()
            }

            // Albums (Artist view)
            SectionHeader {
                text: qsTr("Albums")
                visible: detailModel.albums.length > 0
            }

            Repeater {
                model: detailModel.albums
                delegate: MediaItemDelegate {
                    width: column.width
                    titleText: modelData.name || ""
                    subtitleText: modelData.year > 0 ? String(modelData.year) : (modelData.subtitle || "")
                    imageKey: modelData.imageUrl || ""
                    mediaType: modelData.mediaType || "album"
                    itemId: modelData.itemId || ""
                    provider: modelData.provider || ""
                    uri: modelData.uri || ""
                    libraryItemId: modelData.libraryItemId || ""
                    favorite: !!modelData.favorite
                    onItemClicked: {
                        pageStack.push(Qt.resolvedUrl("MediaDetailPage.qml"), {
                            itemId: modelData.itemId || "",
                            mediaType: modelData.mediaType || "album",
                            provider: modelData.provider || "",
                            uri: modelData.uri || "",
                            title: modelData.name || "",
                            subtitle: modelData.subtitle || "",
                            imageUrl: modelData.imageUrl || ""
                        })
                    }
                }
            }

            // Tracks / Episodes
            SectionHeader {
                text: page.mediaType === "podcast" ? qsTr("Episodes") : qsTr("Tracks")
                visible: detailModel.tracks.length > 0
            }

            Repeater {
                model: detailModel.tracks
                delegate: MediaItemDelegate {
                    width: column.width
                    titleText: (modelData.trackNumber > 0 && page.mediaType === "album")
                               //: %1 is track number, %2 is track title
                               ? qsTr("%1. %2").arg(modelData.trackNumber).arg(modelData.name || "")
                               : (modelData.name || "")
                    subtitleText: modelData.subtitle || ""
                    durationText: modelData.durationText || ""
                    imageKey: modelData.imageUrl || page.effectiveImage
                    mediaType: modelData.mediaType || "track"
                    itemId: modelData.itemId || ""
                    provider: modelData.provider || ""
                    uri: modelData.uri || ""
                    libraryItemId: modelData.libraryItemId || ""
                    favorite: !!modelData.favorite
                    onItemClicked: {
                        if ((page.mediaType === "album" || page.mediaType === "playlist")
                                && page.effectiveUri.length > 0 && modelData.uri) {
                            appController.playerModel.playMedia(page.effectiveUri, "replace", false, modelData.uri)
                        } else if (modelData.uri) {
                            appController.playerModel.playMedia(modelData.uri, "play")
                        }
                    }
                }
            }

            // Audiobook Chapters
            SectionHeader {
                text: qsTr("Chapters")
                visible: (effectiveItem.chapters || []).length > 0
            }

            Repeater {
                model: effectiveItem.chapters || []
                delegate: BackgroundItem {
                    id: chapterItem
                    width: column.width
                    height: Theme.itemSizeSmall
                    onClicked: {
                        if (page.effectiveUri.length > 0) {
                            appController.playerModel.playMedia(page.effectiveUri, "play")
                        }
                    }

                    Row {
                        anchors {
                            fill: parent
                            leftMargin: Theme.horizontalPageMargin
                            rightMargin: Theme.horizontalPageMargin
                        }
                        spacing: Theme.paddingMedium

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - timeLabel.width - Theme.paddingMedium
                            text: modelData.name || qsTr("Chapter %1").arg(index + 1)
                            color: chapterItem.highlighted ? Theme.highlightColor : Theme.primaryColor
                            truncationMode: TruncationMode.Fade
                        }

                        Label {
                            id: timeLabel
                            anchors.verticalCenter: parent.verticalCenter
                            text: appController.formatDuration(modelData.start || 0)
                            font.pixelSize: Theme.fontSizeExtraSmall
                            color: Theme.secondaryColor
                        }
                    }
                }
            }
        }

        VerticalScrollDecorator { }
    }
}
