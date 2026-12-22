import QtQuick 2.6
import Sailfish.Silica 1.0
import harbour.musicassistant 1.0
import "../components"

Page {
    id: page
    allowedOrientations: Orientation.All

    property string mediaType: "album"
    property string pageTitle: qsTr("Library")

    function filterPlaceholder(type) {
        switch (type) {
        case "artist": return qsTr("Filter artists")
        case "album": return qsTr("Filter albums")
        case "track": return qsTr("Filter tracks")
        case "playlist": return qsTr("Filter playlists")
        case "radio": return qsTr("Filter radios")
        case "podcast": return qsTr("Filter podcasts")
        case "audiobook": return qsTr("Filter audiobooks")
        default: return qsTr("Filter items")
        }
    }

    LibraryListModel {
        id: libraryModel
        client: appController.maClient
        mediaType: page.mediaType
    }

    SilicaListView {
        id: listView
        anchors.fill: parent
        anchors.bottomMargin: appWindow.miniPlayerHeight
        clip: true
        model: libraryModel

        PullDownMenu {
            MenuItem {
                text: libraryModel.favoritesOnly
                      ? qsTr("Show All Items")
                      : qsTr("Favorites Only")
                onClicked: libraryModel.favoritesOnly = !libraryModel.favoritesOnly
            }
            MenuItem {
                visible: libraryModel.count > 0 && page.mediaType === "track"
                text: qsTr("Play All Loaded")
                onClicked: {
                    var uris = libraryModel.allPlayableUris()
                    if (uris.length > 0) {
                        appController.playerModel.playMedia(uris, "replace")
                    }
                }
            }
            MenuItem {
                text: qsTr("Refresh")
                onClicked: libraryModel.reload()
            }
        }

        header: Column {
            width: listView.width

            PageHeader {
                title: page.pageTitle
            }

            SearchField {
                id: searchField
                width: parent.width
                placeholderText: page.filterPlaceholder(page.mediaType)
                onTextChanged: libraryModel.searchQuery = text
                EnterKey.iconSource: "image://theme/icon-m-search"
                EnterKey.onClicked: focus = false
            }

            ComboBox {
                width: parent.width
                label: qsTr("Sort By")
                currentIndex: {
                    if (libraryModel.orderBy === "timestamp_added") return 1
                    if (libraryModel.orderBy === "play_count") return 2
                    if (libraryModel.orderBy === "random") return 3
                    return 0
                }
                menu: ContextMenu {
                    MenuItem {
                        text: qsTr("Name (A–Z)")
                        onClicked: libraryModel.orderBy = "sort_name"
                    }
                    MenuItem {
                        text: qsTr("Recently Added")
                        onClicked: libraryModel.orderBy = "timestamp_added"
                    }
                    MenuItem {
                        text: qsTr("Play Count")
                        onClicked: libraryModel.orderBy = "play_count"
                    }
                    MenuItem {
                        text: qsTr("Random")
                        onClicked: libraryModel.orderBy = "random"
                    }
                }
            }
        }

        delegate: MediaItemDelegate {
            titleText: model.name
            subtitleText: model.subtitle
            durationText: model.durationText
            imageKey: model.imageUrl
            mediaType: model.mediaType
            itemId: model.itemId
            provider: model.provider
            uri: model.uri
            libraryItemId: model.libraryItemId
            favorite: model.favorite
            isPlayable: model.isPlayable

            onItemClicked: {
                if (model.mediaType === "artist"
                        || model.mediaType === "album"
                        || model.mediaType === "playlist"
                        || model.mediaType === "podcast"
                        || model.mediaType === "audiobook") {
                    pageStack.push(Qt.resolvedUrl("MediaDetailPage.qml"), {
                        itemId: model.itemId,
                        mediaType: model.mediaType,
                        provider: model.provider,
                        uri: model.uri,
                        title: model.name,
                        subtitle: model.subtitle,
                        imageUrl: model.imageUrl
                    })
                } else if (model.uri.length > 0) {
                    appController.playerModel.playMedia(model.uri, "play")
                }
            }
        }

        footer: Item {
            width: listView.width
            height: libraryModel.loading ? Theme.itemSizeMedium : Theme.paddingLarge

            BusyIndicator {
                anchors.centerIn: parent
                size: BusyIndicatorSize.Small
                running: libraryModel.loading
                visible: running
            }
        }

        ViewPlaceholder {
            enabled: listView.count === 0 && !libraryModel.loading
            text: libraryModel.errorText.length > 0
                  ? libraryModel.errorText
                  : qsTr("No items found")
            hintText: qsTr("Pull down to change filters or refresh")
        }

        VerticalScrollDecorator { }
    }
}
