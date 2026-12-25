import QtQuick 2.6
import Sailfish.Silica 1.0

Page {
    id: page

    property bool tokenAuthMode: false
    property bool remoteWebRtcMode: false
    property bool cleartextConfirmed: false

    allowedOrientations: Orientation.All

    function syncSavedUrl() {
        var url = appController.serverUrl
        if (!url || url.length === 0) {
            return
        }
        if (appController.isWebRtcUrl(url)) {
            remoteWebRtcMode = true
            if (remoteIdField.text.length === 0) {
                remoteIdField.text = url.replace(/^webrtc:\/\//i, "").toUpperCase()
            }
        } else if (serverUrlField.text.length === 0) {
            serverUrlField.text = url
        }
    }

    onStatusChanged: {
        if (status === PageStatus.Active
                && !appController.connected
                && !appController.discovery.scanning
                && appController.discovery.servers.length === 0) {
            appController.discovery.startDiscovery()
        }
    }

    function activeTargetInput() {
        if (page.remoteWebRtcMode) {
            return appController.makeWebRtcUrl(remoteIdField.text)
        }
        return serverUrlField.text
    }

    function hasValidTargetInput() {
        if (page.remoteWebRtcMode) {
            return appController.isValidRemoteId(remoteIdField.text)
        }
        return serverUrlField.text.length > 0
    }

    function submitConnect() {
        if (appController.busy || !hasValidTargetInput()) {
            return
        }
        var targetUrl = activeTargetInput()
        if (!page.remoteWebRtcMode
                && appController.isCleartextRemoteUrl(targetUrl)
                && !cleartextConfirmed) {
            pageStack.push(cleartextWarningDialog)
            return
        }
        if (page.tokenAuthMode) {
            appController.connectWithToken(targetUrl, tokenField.text)
        } else {
            appController.connectWithCredentials(targetUrl,
                                                 usernameField.text,
                                                 passwordField.text)
        }
    }

    Component {
        id: cleartextWarningDialog
        Dialog {
            id: warnDlg
            readonly property bool isDialog: true
            allowedOrientations: Orientation.All

            onAccepted: {
                page.cleartextConfirmed = true
                page.submitConnect()
            }

            SilicaFlickable {
                anchors.fill: parent
                contentHeight: warnCol.height + Theme.paddingLarge

                Column {
                    id: warnCol
                    width: warnDlg.width
                    spacing: Theme.paddingMedium

                    DialogHeader {
                        title: qsTr("Unencrypted Connection")
                        acceptText: qsTr("Connect Anyway")
                        cancelText: qsTr("Cancel")
                    }

                    Label {
                        x: Theme.horizontalPageMargin
                        width: parent.width - 2 * Theme.horizontalPageMargin
                        wrapMode: Text.Wrap
                        color: Theme.primaryColor
                        text: qsTr("This URL uses plain HTTP for a non-local host. Your credentials and token will be sent unencrypted over the network.")
                    }
                }
            }
        }
    }

    RemorsePopup {
        id: clearSecretsRemorse
    }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        PullDownMenu {
            MenuItem {
                text: qsTr("Diagnostics")
                onClicked: pageStack.push(Qt.resolvedUrl("DiagnosticsPage.qml"))
            }
            MenuItem {
                text: qsTr("Clear Stored Secrets")
                onClicked: clearSecretsRemorse.execute(
                               qsTr("Clearing all stored secrets"),
                               function() { appController.clearStoredSecrets() })
            }
            MenuItem {
                text: appController.discovery.scanning
                      ? qsTr("Stop LAN Scan")
                      : qsTr("Scan LAN for Servers")
                onClicked: {
                    if (appController.discovery.scanning) {
                        appController.discovery.stopDiscovery()
                    } else {
                        appController.discovery.startDiscovery()
                    }
                }
            }
        }

        Column {
            id: column
            anchors.horizontalCenter: parent.horizontalCenter
            width: Screen.sizeCategory >= Screen.Large
                   ? Math.min(page.width, Theme.itemSizeHuge * 6)
                   : page.width
            spacing: Theme.paddingMedium

            PageHeader {
                title: qsTr("Connect to Server")
            }

            SectionHeader {
                text: qsTr("Discovered on LAN")
                visible: appController.discovery.scanning || appController.discovery.servers.length > 0
            }

            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                size: BusyIndicatorSize.Small
                running: appController.discovery.scanning
                visible: running && appController.discovery.servers.length === 0
            }

            Repeater {
                model: appController.discovery.servers
                delegate: BackgroundItem {
                    id: serverItem
                    width: column.width
                    height: Theme.itemSizeMedium
                    onClicked: {
                        page.remoteWebRtcMode = false
                        serverUrlField.text = modelData.url
                    }

                    Column {
                        anchors {
                            left: parent.left
                            right: parent.right
                            verticalCenter: parent.verticalCenter
                            leftMargin: Theme.horizontalPageMargin
                            rightMargin: Theme.horizontalPageMargin
                        }
                        Label {
                            width: parent.width
                            text: modelData.name
                            color: serverItem.highlighted ? Theme.highlightColor : Theme.primaryColor
                            truncationMode: TruncationMode.Fade
                        }
                        Label {
                            width: parent.width
                            text: modelData.url
                            font.pixelSize: Theme.fontSizeExtraSmall
                            color: serverItem.highlighted ? Theme.secondaryHighlightColor : Theme.secondaryColor
                            truncationMode: TruncationMode.Fade
                        }
                    }
                }
            }

            SectionHeader {
                text: qsTr("Server & Authentication")
            }

            ComboBox {
                id: connectionTypeCombo
                width: parent.width
                label: qsTr("Connection Type")
                currentIndex: page.remoteWebRtcMode ? 1 : 0
                menu: ContextMenu {
                    MenuItem {
                        text: qsTr("Direct URL (LAN / HTTPS)")
                        onClicked: page.remoteWebRtcMode = false
                    }
                    MenuItem {
                        text: qsTr("Remote ID (WebRTC)")
                        onClicked: page.remoteWebRtcMode = true
                    }
                }
            }

            TextField {
                id: serverUrlField
                width: parent.width
                visible: !page.remoteWebRtcMode
                label: qsTr("Server URL")
                placeholderText: qsTr("http://192.168.1.10:8095")
                inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                EnterKey.enabled: text.length > 0
                EnterKey.iconSource: "image://theme/icon-m-enter-next"
                EnterKey.onClicked: tokenAuthMode ? tokenField.focus = true : usernameField.focus = true
                onTextChanged: page.cleartextConfirmed = false
                Component.onCompleted: page.syncSavedUrl()
                Connections {
                    target: appController
                    onServerInfoChanged: page.syncSavedUrl()
                }
            }

            TextField {
                id: remoteIdField
                width: parent.width
                visible: page.remoteWebRtcMode
                label: qsTr("Remote ID")
                placeholderText: qsTr("26-character Music Assistant Remote ID")
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                EnterKey.enabled: appController.isValidRemoteId(text)
                EnterKey.iconSource: "image://theme/icon-m-enter-next"
                EnterKey.onClicked: tokenAuthMode ? tokenField.focus = true : usernameField.focus = true
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                visible: page.remoteWebRtcMode
                wrapMode: Text.Wrap
                color: Theme.secondaryColor
                font.pixelSize: Theme.fontSizeExtraSmall
                text: qsTr("Connects peer-to-peer via WebRTC (%1) with DTLS certificate pinning from the Remote ID.")
                      .arg(appController.signalingUrl)
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                visible: !page.remoteWebRtcMode
                         && serverUrlField.text.length > 0
                         && appController.isCleartextRemoteUrl(serverUrlField.text)
                wrapMode: Text.Wrap
                color: Theme.secondaryHighlightColor
                font.pixelSize: Theme.fontSizeExtraSmall
                text: qsTr("Warning: Cleartext HTTP on a remote host does not encrypt credentials. Prefer HTTPS.")
            }

            ComboBox {
                id: authModeCombo
                width: parent.width
                label: qsTr("Sign-in Method")
                currentIndex: page.tokenAuthMode ? 1 : 0
                menu: ContextMenu {
                    MenuItem {
                        text: qsTr("Username & Password")
                        onClicked: page.tokenAuthMode = false
                    }
                    MenuItem {
                        text: qsTr("Long-Lived Access Token")
                        onClicked: page.tokenAuthMode = true
                    }
                }
            }

            TextField {
                id: usernameField
                width: parent.width
                visible: !page.tokenAuthMode
                label: qsTr("Username")
                placeholderText: qsTr("Music Assistant username")
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                EnterKey.enabled: text.length > 0
                EnterKey.iconSource: "image://theme/icon-m-enter-next"
                EnterKey.onClicked: passwordField.focus = true
            }

            PasswordField {
                id: passwordField
                width: parent.width
                visible: !page.tokenAuthMode
                label: qsTr("Password")
                EnterKey.enabled: text.length > 0 && page.hasValidTargetInput()
                EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                EnterKey.onClicked: page.submitConnect()
            }

            PasswordField {
                id: tokenField
                width: parent.width
                visible: page.tokenAuthMode
                label: qsTr("Access Token")
                placeholderText: qsTr("Paste token from MA Settings -> Profile")
                EnterKey.enabled: text.length > 0 && page.hasValidTargetInput()
                EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                EnterKey.onClicked: page.submitConnect()
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                visible: appController.errorMessage !== ""
                wrapMode: Text.Wrap
                color: Theme.errorColor
                font.pixelSize: Theme.fontSizeSmall
                text: appController.errorMessage
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                visible: appController.statusText !== ""
                wrapMode: Text.Wrap
                color: Theme.secondaryHighlightColor
                font.pixelSize: Theme.fontSizeSmall
                text: appController.statusText
            }

            Button {
                id: connectButton
                anchors.horizontalCenter: parent.horizontalCenter
                text: appController.busy ? qsTr("Connecting...") : qsTr("Connect")
                enabled: !appController.busy && page.hasValidTargetInput()
                onClicked: page.submitConnect()
            }

            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                size: BusyIndicatorSize.Medium
                running: appController.busy
                visible: running
            }
        }

        VerticalScrollDecorator { }
    }
}
