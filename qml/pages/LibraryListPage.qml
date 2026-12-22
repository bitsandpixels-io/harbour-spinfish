import QtQuick 2.6
import Sailfish.Silica 1.0
import harbour.musicassistant 1.0
import "../components"

Page {
    id: page
    allowedOrientations: Orientation.All

    property string mediaType: "album"
    property string pageTitle: qsTr("Library")

    LibraryListModel {
        id: libraryModel
        client: appController.maClient
        mediaType: page.mediaType
    }

    SilicaListView {
        id: listView
        anchors.fill: parent
        anchors.bottomMargin: appWindow.miniPlayerHeight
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
                text: qsTr("Sort: Name (A-Z)")
                onClicked: libraryModel.orderBy = "sort_name"
            }
            MenuItem {
                text: qsTr("Sort: Recently Added")
                onClicked: libraryModel.orderBy = "timestamp_added"
            }
            MenuItem {
                text: qsTr("Sort: Play Count")
                onClicked: libraryModel.orderBy = "play_count"
            }
            MenuItem {
                text: qsTr("Sort: Random")
                onClicked: libraryModel.orderBy = "random"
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
                placeholderText: qsTr("Filter %1").arg(page.pageTitle.toLowerCase())
                onTextChanged: libraryModel.searchQuery = text
                EnterKey.iconSource: "image://theme/icon-m-search"
                EnterKey.onClicked: focus = false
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
