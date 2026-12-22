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
        clip: true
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
                id: playerPickerChip
                width: parent.width
                height: Math.max(Theme.itemSizeSmall, chipCol.implicitHeight + Theme.paddingSmall)
                onClicked: pageStack.push(Qt.resolvedUrl("../components/PlayerPickerPage.qml"))

                Row {
                    anchors {
                        fill: parent
                        leftMargin: Theme.horizontalPageMargin
                        rightMargin: Theme.horizontalPageMargin
                    }
                    spacing: Theme.paddingMedium

                    Icon {
                        anchors.verticalCenter: parent.verticalCenter
                        source: "image://theme/icon-m-speaker"
                        highlighted: playerPickerChip.highlighted
                        width: Theme.iconSizeSmallPlus
                        height: Theme.iconSizeSmallPlus
                    }

                    Column {
                        id: chipCol
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - Theme.iconSizeSmallPlus - Theme.iconSizeSmall - 2 * Theme.paddingMedium

                        Label {
                            width: parent.width
                            visible: appController.playerModel.hasActivePlayer
                            text: qsTr("Active Player")
                            color: Theme.secondaryHighlightColor
                            font.pixelSize: Theme.fontSizeExtraSmall
                            truncationMode: TruncationMode.Fade
                        }

                        Label {
                            width: parent.width
                            text: appController.playerModel.hasActivePlayer
                                  ? appController.playerModel.activePlayerName
                                  : qsTr("Select Player")
                            color: Theme.highlightColor
                            font.pixelSize: Theme.fontSizeSmall
                            truncationMode: TruncationMode.Fade
                        }
                    }

                    Icon {
                        anchors.verticalCenter: parent.verticalCenter
                        source: "image://theme/icon-m-right"
                        highlighted: playerPickerChip.highlighted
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

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                visible: homeModel.errorText.length > 0
                wrapMode: Text.Wrap
                color: Theme.errorColor
                font.pixelSize: Theme.fontSizeSmall
                text: homeModel.errorText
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
                    id: recItem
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
                            Icon {
                                anchors.centerIn: parent
                                visible: recImg.status !== Image.Ready
                                source: "image://theme/icon-m-music"
                                highlighted: recItem.highlighted
                                width: Theme.iconSizeMedium
                                height: Theme.iconSizeMedium
                            }
                        }

                        Label {
                            width: parent.width
                            text: modelData.name || ""
                            font.pixelSize: Theme.fontSizeExtraSmall
                            color: recItem.highlighted ? Theme.highlightColor : Theme.primaryColor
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
                            id: discoItem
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
                                    Icon {
                                        anchors.centerIn: parent
                                        visible: discoImg.status !== Image.Ready
                                        source: "image://theme/icon-m-music"
                                        highlighted: discoItem.highlighted
                                        width: Theme.iconSizeMedium
                                        height: Theme.iconSizeMedium
                                    }
                                }

                                Label {
                                    width: parent.width
                                    text: modelData.name || ""
                                    font.pixelSize: Theme.fontSizeExtraSmall
                                    color: discoItem.highlighted ? Theme.highlightColor : Theme.primaryColor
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

            Grid {
                width: column.width
                columns: Screen.sizeCategory >= Screen.Large ? 2 : 1

                Repeater {
                    model: page.libraryCategories
                    delegate: BackgroundItem {
                        id: catItem
                        width: column.width / (Screen.sizeCategory >= Screen.Large ? 2 : 1)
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

                            Icon {
                                anchors.verticalCenter: parent.verticalCenter
                                source: modelData.icon
                                highlighted: catItem.highlighted
                                width: Theme.iconSizeMedium
                                height: Theme.iconSizeMedium
                            }

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.width - Theme.iconSizeMedium - Theme.iconSizeSmall - 2 * Theme.paddingMedium
                                text: modelData.title
                                color: catItem.highlighted ? Theme.highlightColor : Theme.primaryColor
                            }

                            Icon {
                                anchors.verticalCenter: parent.verticalCenter
                                source: "image://theme/icon-m-right"
                                highlighted: catItem.highlighted
                                width: Theme.iconSizeSmall
                                height: Theme.iconSizeSmall
                            }
                        }
                    }
                }
            }

            BackgroundItem {
                id: browseItem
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

                    Icon {
                        anchors.verticalCenter: parent.verticalCenter
                        source: "image://theme/icon-m-folder"
                        highlighted: browseItem.highlighted
                        width: Theme.iconSizeMedium
                        height: Theme.iconSizeMedium
                    }

                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - Theme.iconSizeMedium - Theme.iconSizeSmall - 2 * Theme.paddingMedium
                        text: qsTr("Browse Folders & Providers")
                        color: browseItem.highlighted ? Theme.highlightColor : Theme.primaryColor
                    }

                    Icon {
                        anchors.verticalCenter: parent.verticalCenter
                        source: "image://theme/icon-m-right"
                        highlighted: browseItem.highlighted
                        width: Theme.iconSizeSmall
                        height: Theme.iconSizeSmall
                    }
                }
            }
        }

        VerticalScrollDecorator { }
    }
}
