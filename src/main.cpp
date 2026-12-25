#ifdef QT_QML_DEBUG
#include <QtQuick>
#endif

#include <sailfishapp.h>

#include <QCoreApplication>
#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickView>
#include <memory>

#include "AppVersion.h"
#include "app/AppController.h"
#include "app/DebugLog.h"
#include "ma/BrowseModel.h"
#include "ma/HomeModel.h"
#include "ma/LibraryListModel.h"
#include "ma/MaClient.h"
#include "ma/MediaDetailModel.h"
#include "ma/PlayerListModel.h"
#include "ma/QueueListModel.h"
#include "ma/SearchModel.h"
#include "platform/BluetoothMonitor.h"
#include "platform/MprisAdapter.h"
#include "sendspin/SendspinPlayer.h"
#include "transport/IMaTransport.h"
#include "transport/MaHttpClient.h"
#include "transport/MaImageProvider.h"
#include "transport/MdnsDiscovery.h"

int main(int argc, char *argv[])
{
    // Match [X-Sailjail] OrganizationName and ApplicationName in .desktop before
    // any QStandardPaths or Sailfish.Secrets calls. If these drift by even one
    // character, Sailjail silently sends config/cache/secrets to limbo.
    QCoreApplication::setOrganizationName(QStringLiteral("org.bitsandpixels.spinfish"));
    QCoreApplication::setApplicationName(QStringLiteral("harbour-spinfish"));
    QCoreApplication::setApplicationVersion(QStringLiteral(APP_VERSION));

    // Expose C++ enums/singletons as uncreatable QML types so QML gets typed
    // properties and enum constants without trying to instantiate a second controller.
    qmlRegisterUncreatableType<ma::IMaTransport>("harbour.spinfish", 1, 0, "IMaTransport",
                                                 QStringLiteral("Enum container"));
    qmlRegisterUncreatableType<ma::MaClient>("harbour.spinfish", 1, 0, "MaClient",
                                             QStringLiteral("Owned by AppController"));
    qmlRegisterUncreatableType<ma::PlayerListModel>("harbour.spinfish", 1, 0, "PlayerListModel",
                                                    QStringLiteral("Owned by AppController"));
    qmlRegisterUncreatableType<ma::QueueListModel>("harbour.spinfish", 1, 0, "QueueListModel",
                                                   QStringLiteral("Owned by AppController"));
    qmlRegisterUncreatableType<ma::MprisAdapter>("harbour.spinfish", 1, 0, "MprisAdapter",
                                                 QStringLiteral("Owned by AppController"));
    qmlRegisterUncreatableType<ma::SendspinPlayer>("harbour.spinfish", 1, 0, "SendspinPlayer",
                                                   QStringLiteral("Owned by AppController"));
    qmlRegisterUncreatableType<ma::BluetoothMonitor>("harbour.spinfish", 1, 0, "BluetoothMonitor",
                                                     QStringLiteral("Owned by AppController"));
    qmlRegisterUncreatableType<ma::MdnsDiscovery>("harbour.spinfish", 1, 0, "MdnsDiscovery",
                                                  QStringLiteral("Owned by AppController"));

    qmlRegisterType<ma::HomeModel>("harbour.spinfish", 1, 0, "HomeModel");
    qmlRegisterType<ma::LibraryListModel>("harbour.spinfish", 1, 0, "LibraryListModel");
    qmlRegisterType<ma::BrowseModel>("harbour.spinfish", 1, 0, "BrowseModel");
    qmlRegisterType<ma::SearchModel>("harbour.spinfish", 1, 0, "SearchModel");
    qmlRegisterType<ma::MediaDetailModel>("harbour.spinfish", 1, 0, "MediaDetailModel");

    // SailfishApp::application() loads translations/<appname>-<locale>.qm
    // from the application data directory for QLocale::system().
    std::unique_ptr<QGuiApplication> app(SailfishApp::application(argc, argv));

    ma::DebugLog::install();

    ma::AppController controller;
    std::unique_ptr<QQuickView> view(SailfishApp::createView());

    // QQmlEngine takes ownership of MaImageProvider; clear our back-pointer
    // before the engine dies so AppController never pokes a dangling provider.
    auto *imageProvider = new ma::MaImageProvider(controller.httpClient());
    controller.setImageProvider(imageProvider);
    QObject::connect(view->engine(), &QObject::destroyed, &controller, [&controller]() {
        controller.setImageProvider(nullptr);
    });
    view->engine()->addImageProvider(QStringLiteral("ma"), imageProvider);

    view->rootContext()->setContextProperty(QStringLiteral("appController"), &controller);
    view->setSource(SailfishApp::pathToMainQml());
    view->show();

    // Kick off saved-credential lookup & LAN discovery after QML is wired up
    // so early status/TLS signals already have listeners.
    controller.initialize();

    return app->exec();
}
