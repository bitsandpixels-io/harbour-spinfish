import QtQuick 2.6
import Sailfish.Silica 1.0

Dialog {
    id: dialog
    readonly property bool isTlsCertDialog: true
    readonly property bool suppressMiniPlayer: true
    readonly property bool isDialog: true

    allowedOrientations: Orientation.All
    canAccept: appController.pendingTlsFingerprint.length > 0

    onAccepted: appController.trustPendingCertificate()
    onRejected: appController.rejectPendingCertificate()

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            anchors.horizontalCenter: parent.horizontalCenter
            width: Screen.sizeCategory >= Screen.Large
                   ? Math.min(dialog.width, Theme.itemSizeHuge * 6)
                   : dialog.width
            spacing: Theme.paddingMedium

            DialogHeader {
                title: qsTr("Untrusted Certificate")
                acceptText: qsTr("Trust")
                cancelText: qsTr("Cancel")
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                wrapMode: Text.Wrap
                color: Theme.primaryColor
                text: qsTr("The server presented a TLS certificate that could not be verified. Trust this certificate for future connections?")
            }

            DetailItem {
                label: qsTr("Host")
                value: appController.pendingTlsHostPort
            }

            DetailItem {
                label: qsTr("Subject")
                value: appController.pendingTlsSubject
            }

            DetailItem {
                label: qsTr("Error")
                value: appController.pendingTlsErrorSummary
            }

            SectionHeader {
                text: qsTr("SHA-256 Fingerprint")
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                wrapMode: Text.WrapAnywhere
                font.pixelSize: Theme.fontSizeExtraSmall
                color: Theme.highlightColor
                text: appController.pendingTlsFingerprint
            }
        }

        VerticalScrollDecorator { }
    }
}
