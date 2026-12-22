import QtQuick 2.6
import Sailfish.Silica 1.0
import harbour.musicassistant 1.0
import "../components"

Page {
    id: page
    allowedOrientations: Orientation.All

    HomeModel {
        id: homeModel
        client: appController.maClient
    }

    function openOrPlayItem(item) {
        if (!item) {
            return
        }
        var mt = item.mediaType || ""
        if (mt === "artist" || mt === "album" || mt === "playlist"
                || mt === "podcast" || mt === "audiobook") {
            pageStack.push(Qt.resolvedUrl("MediaDetailPage.qml"), {
                itemId: item.itemId || "",
                mediaType: mt,
                provider: item.provider || "",
                uri: item.uri || "",
                title: item.name || "",
                subtitle: item.subtitle || "",
                imageUrl: item.imageUrl || ""
            })
        } else if (item.uri && item.uri.length > 0) {
            appController.playerModel.playMedia(item.uri, "play")
        }
    }

    readonly property var libraryCategories: [
        { title: qsTr("Artists"), mediaType: "artist", icon: "image://theme/icon-m-media-artists" },
        { title: qsTr("Albums"), mediaType: "album", icon: "image://theme/icon-m-media-albums" },
        { title: qsTr("Tracks"), mediaType: "track", icon: "image://theme/icon-m-media-songs" },
        { title: qsTr("Playlists"), mediaType: "playlist", icon: "image://theme/icon-m-media-playlists" },
        { title: qsTr("Radios"), mediaType: "radio", icon: "image://theme/icon-m-media-radio" },
        { title: qsTr("Podcasts"), mediaType: "podcast", icon: "image://theme/icon-m-mic" },
        { title: qsTr("Audiobooks"), mediaType: "audiobook", icon: "image://theme/icon-m-book" }
    ]

    SilicaFlickable {
        anchors.fill: parent
        anchors.bottomMargin: appWindow.miniPlayerHeight
        contentHeight: column.height + Theme.paddingLarge

        PullDownMenu {
            MenuItem {
                text: qsTr("Settings")
                onClicked: pageStack.push(Qt.resolvedUrl("SettingsPage.qml"))
            }
            MenuItem {
                text: qsTr("Players & Groups")
                onClicked: pageStack.push(Qt.resolvedUrl("PlayersPage.qml"))
            }
            MenuItem {
                text: qsTr("Search")
                onClicked: pageStack.push(Qt.resolvedUrl("SearchPage.qml"))
            }
            MenuItem {
                text: qsTr("Refresh")
                onClicked: {
                    homeModel.reload()
                    appController.playerModel.refresh()
                }
            }
        }

        Column {
            id: column
            width: page.width
            spacing: Theme.paddingMedium

            PageHeader {
                title: qsTr("Music Assistant")
            }

            // Active player selector chip
            BackgroundItem {
                width: parent.width
                height: Theme.itemSizeSmall
                onClicked: pageStack.push(Qt.resolvedUrl("../components/PlayerPickerSheet.qml"))

                Row {
                    anchors {
                        fill: parent
                        leftMargin: Theme.horizontalPageMargin
                        rightMargin: Theme.horizontalPageMargin
                    }
                    spacing: Theme.paddingMedium

                    Image {
                        anchors.verticalCenter: parent.verticalCenter
                        source: "image://theme/icon-m-speaker"
                        width: Theme.iconSizeSmallPlus
                        height: Theme.iconSizeSmallPlus
                    }

                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - Theme.iconSizeSmallPlus - Theme.iconSizeSmall - 2 * Theme.paddingMedium
                        text: appController.playerModel.hasActivePlayer
                              ? qsTr("Player: %1").arg(appController.playerModel.activePlayerName)
                              : qsTr("Select Player")
                        color: Theme.highlightColor
                        font.pixelSize: Theme.fontSizeSmall
                        truncationMode: TruncationMode.Fade
                    }

                    Image {
                        anchors.verticalCenter: parent.verticalCenter
                        source: "image://theme/icon-m-right"
                        width: Theme.iconSizeSmall
                        height: Theme.iconSizeSmall
                    }
                }
            }

            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                size: BusyIndicatorSize.Medium
                running: homeModel.loading && homeModel.recentlyPlayed.length === 0
                         && homeModel.recommendations.length === 0
                visible: running
            }

            // Recently Played horizontal carousel
            SectionHeader {
                text: qsTr("Recently Played")
                visible: homeModel.recentlyPlayed.length > 0
            }

            SilicaListView {
                width: parent.width
                height: Theme.itemSizeExtraLarge + Theme.fontSizeSmall * 2.6 + Theme.paddingMedium
                visible: homeModel.recentlyPlayed.length > 0
                orientation: ListView.Horizontal
                spacing: Theme.paddingMedium
                leftMargin: Theme.horizontalPageMargin
                rightMargin: Theme.horizontalPageMargin
                model: homeModel.recentlyPlayed
                clip: true

                delegate: BackgroundItem {
                    width: Theme.itemSizeExtraLarge * 1.15
                    height: ListView.view.height
                    onClicked: page.openOrPlayItem(modelData)

                    Column {
                        anchors.fill: parent
                        spacing: Theme.paddingSmall / 2

                        Rectangle {
                            width: parent.width
                            height: Theme.itemSizeExtraLarge
                            radius: Theme.paddingSmall / 2
                            color: Theme.rgba(Theme.highlightBackgroundColor, 0.14)
                            clip: true

                            Image {
                                id: recImg
                                anchors.fill: parent
                                source: modelData.imageUrl
                                        ? appController.artworkImageSource(modelData.imageUrl)
                                        : ""
                                fillMode: Image.PreserveAspectCrop
                                asynchronous: true
                            }
                            Image {
                                anchors.centerIn: parent
                                visible: recImg.status !== Image.Ready
                                source: "image://theme/icon-m-music"
                                width: Theme.iconSizeMedium
                                height: Theme.iconSizeMedium
                            }
                        }

                        Label {
                            width: parent.width
                            text: modelData.name || ""
                            font.pixelSize: Theme.fontSizeExtraSmall
                            color: parent.parent.highlighted ? Theme.highlightColor : Theme.primaryColor
                            truncationMode: TruncationMode.Fade
                        }
                        Label {
                            width: parent.width
                            visible: text.length > 0
                            text: modelData.subtitle || ""
                            font.pixelSize: Theme.fontSizeTiny
                            color: Theme.secondaryColor
                            truncationMode: TruncationMode.Fade
                        }
                    }
                }
            }

            // In Progress (Podcasts / Audiobooks)
            SectionHeader {
                text: qsTr("In Progress")
                visible: homeModel.inProgress.length > 0
            }

            Repeater {
                model: homeModel.inProgress
                delegate: MediaItemDelegate {
                    width: column.width
                    titleText: modelData.name || ""
                    subtitleText: modelData.subtitle || ""
                    durationText: modelData.durationText || ""
                    imageKey: modelData.imageUrl || ""
                    mediaType: modelData.mediaType || ""
                    itemId: modelData.itemId || ""
                    provider: modelData.provider || ""
                    uri: modelData.uri || ""
                    libraryItemId: modelData.libraryItemId || ""
                    favorite: !!modelData.favorite
                    isPlayable: modelData.isPlayable !== false
                    onItemClicked: page.openOrPlayItem(modelData)
                }
            }

            // Recommendations / Discover sections
            Repeater {
                model: homeModel.recommendations
                delegate: Column {
                    width: column.width
                    spacing: Theme.paddingSmall

                    SectionHeader {
                        text: modelData.name || qsTr("Discover")
                    }

                    SilicaListView {
                        width: parent.width
                        height: Theme.itemSizeExtraLarge + Theme.fontSizeSmall * 2.6 + Theme.paddingMedium
                        orientation: ListView.Horizontal
                        spacing: Theme.paddingMedium
                        leftMargin: Theme.horizontalPageMargin
                        rightMargin: Theme.horizontalPageMargin
                        model: modelData.items || []
                        clip: true

                        delegate: BackgroundItem {
                            width: Theme.itemSizeExtraLarge * 1.15
                            height: ListView.view.height
                            onClicked: page.openOrPlayItem(modelData)

                            Column {
                                anchors.fill: parent
                                spacing: Theme.paddingSmall / 2

                                Rectangle {
                                    width: parent.width
                                    height: Theme.itemSizeExtraLarge
                                    radius: Theme.paddingSmall / 2
                                    color: Theme.rgba(Theme.highlightBackgroundColor, 0.14)
                                    clip: true

                                    Image {
                                        id: discoImg
                                        anchors.fill: parent
                                        source: modelData.imageUrl
                                                ? appController.artworkImageSource(modelData.imageUrl)
                                                : ""
                                        fillMode: Image.PreserveAspectCrop
                                        asynchronous: true
                                    }
                                    Image {
                                        anchors.centerIn: parent
                                        visible: discoImg.status !== Image.Ready
                                        source: "image://theme/icon-m-music"
                                        width: Theme.iconSizeMedium
                                        height: Theme.iconSizeMedium
                                    }
                                }

                                Label {
                                    width: parent.width
                                    text: modelData.name || ""
                                    font.pixelSize: Theme.fontSizeExtraSmall
                                    color: parent.parent.highlighted ? Theme.highlightColor : Theme.primaryColor
                                    truncationMode: TruncationMode.Fade
                                }
                                Label {
                                    width: parent.width
                                    visible: text.length > 0
                                    text: modelData.subtitle || ""
                                    font.pixelSize: Theme.fontSizeTiny
                                    color: Theme.secondaryColor
                                    truncationMode: TruncationMode.Fade
                                }
                            }
                        }
                    }
                }
            }

            // Library Categories
            SectionHeader {
                text: qsTr("Library")
            }

            Repeater {
                model: page.libraryCategories
                delegate: BackgroundItem {
                    width: column.width
                    height: Theme.itemSizeSmall

                    onClicked: {
                        pageStack.push(Qt.resolvedUrl("LibraryListPage.qml"), {
                            mediaType: modelData.mediaType,
                            pageTitle: modelData.title
                        })
                    }

                    Row {
                        anchors {
                            fill: parent
                            leftMargin: Theme.horizontalPageMargin
                            rightMargin: Theme.horizontalPageMargin
                        }
                        spacing: Theme.paddingMedium

                        Image {
                            anchors.verticalCenter: parent.verticalCenter
                            source: modelData.icon
                            width: Theme.iconSizeMedium
                            height: Theme.iconSizeMedium
                        }

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - Theme.iconSizeMedium - Theme.iconSizeSmall - 2 * Theme.paddingMedium
                            text: modelData.title
                            color: parent.parent.highlighted ? Theme.highlightColor : Theme.primaryColor
                        }

                        Image {
                            anchors.verticalCenter: parent.verticalCenter
                            source: "image://theme/icon-m-right"
                            width: Theme.iconSizeSmall
                            height: Theme.iconSizeSmall
                        }
                    }
                }
            }

            BackgroundItem {
                width: column.width
                height: Theme.itemSizeSmall
                onClicked: pageStack.push(Qt.resolvedUrl("BrowsePage.qml"), {
                    path: "",
                    pageTitle: qsTr("Browse Folders")
                })

                Row {
                    anchors {
                        fill: parent
                        leftMargin: Theme.horizontalPageMargin
                        rightMargin: Theme.horizontalPageMargin
                    }
                    spacing: Theme.paddingMedium

                    Image {
                        anchors.verticalCenter: parent.verticalCenter
                        source: "image://theme/icon-m-folder"
                        width: Theme.iconSizeMedium
                        height: Theme.iconSizeMedium
                    }

                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - Theme.iconSizeMedium - Theme.iconSizeSmall - 2 * Theme.paddingMedium
                        text: qsTr("Browse Folders & Providers")
                        color: parent.parent.highlighted ? Theme.highlightColor : Theme.primaryColor
                    }

                    Image {
                        anchors.verticalCenter: parent.verticalCenter
                        source: "image://theme/icon-m-right"
                        width: Theme.iconSizeSmall
                        height: Theme.iconSizeSmall
                    }
                }
            }
        }

        VerticalScrollDecorator { }
    }
}
