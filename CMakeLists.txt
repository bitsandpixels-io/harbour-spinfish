cmake_minimum_required(VERSION 3.16)
project(harbour-music-assistant VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

option(BUILD_TESTING "Build unit tests" OFF)

include(GNUInstallDirs)
include(FindPkgConfig)

find_package(Qt5 COMPONENTS
    Core
    Network
    Qml
    Gui
    Quick
    WebSockets
    Multimedia
    DBus
    Concurrent
    REQUIRED
)

pkg_search_module(SAILFISH REQUIRED sailfishapp)
pkg_search_module(KEEPALIVE REQUIRED keepalive)
pkg_search_module(SAILFISH_SECRETS REQUIRED sailfishsecrets)
pkg_search_module(OPENSSL_CRYPTO REQUIRED libcrypto)

# Build vendored BSD-3 libopus strictly as a static PIC library with no install targets.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(_saved_build_shared "${BUILD_SHARED_LIBS}")
set(_saved_build_testing "${BUILD_TESTING}")
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/opus EXCLUDE_FROM_ALL)
set_target_properties(opus PROPERTIES POSITION_INDEPENDENT_CODE ON)
set(BUILD_SHARED_LIBS "${_saved_build_shared}" CACHE BOOL "" FORCE)
set(BUILD_TESTING "${_saved_build_testing}" CACHE BOOL "" FORCE)

add_library(harbour_ma_core STATIC
    src/app/AppController.h
    src/app/AppController.cpp
    src/app/PlatformProbe.h
    src/app/PlatformProbe.cpp
    src/app/SecretStore.h
    src/app/SecretStore.cpp
    src/app/SettingsStore.h
    src/app/SettingsStore.cpp
    src/ma/BrowseModel.h
    src/ma/BrowseModel.cpp
    src/ma/HomeModel.h
    src/ma/HomeModel.cpp
    src/ma/LibraryListModel.h
    src/ma/LibraryListModel.cpp
    src/ma/MaClient.h
    src/ma/MaClient.cpp
    src/ma/MaModels.h
    src/ma/MaModels.cpp
    src/ma/MediaDetailModel.h
    src/ma/MediaDetailModel.cpp
    src/ma/PlayerListModel.h
    src/ma/PlayerListModel.cpp
    src/ma/QueueListModel.h
    src/ma/QueueListModel.cpp
    src/ma/SearchModel.h
    src/ma/SearchModel.cpp
    src/platform/BluetoothMonitor.h
    src/platform/BluetoothMonitor.cpp
    src/platform/KeepAliveManager.h
    src/platform/KeepAliveManager.cpp
    src/platform/MprisAdapter.h
    src/platform/MprisAdapter.cpp
    src/sendspin/AudioDecoder.h
    src/sendspin/AudioDecoder.cpp
    src/sendspin/AudioOutputSink.h
    src/sendspin/AudioOutputSink.cpp
    src/sendspin/ClockSyncFilter.h
    src/sendspin/ClockSyncFilter.cpp
    src/sendspin/ISendspinTransport.h
    src/sendspin/JitterBuffer.h
    src/sendspin/JitterBuffer.cpp
    src/sendspin/NoiseSession.h
    src/sendspin/NoiseSession.cpp
    src/sendspin/SendspinPlayer.h
    src/sendspin/SendspinPlayer.cpp
    src/sendspin/SendspinWsTransport.h
    src/sendspin/SendspinWsTransport.cpp
    src/transport/DirectWsTransport.h
    src/transport/DirectWsTransport.cpp
    src/transport/IMaImageFetcher.h
    src/transport/IMaTransport.h
    src/transport/MaHttpClient.h
    src/transport/MaHttpClient.cpp
    src/transport/MaImageProvider.h
    src/transport/MaImageProvider.cpp
    src/transport/MdnsDiscovery.h
    src/transport/MdnsDiscovery.cpp
    src/transport/TlsUtils.h
)

target_include_directories(harbour_ma_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/dr_flac
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/opus/include
    ${KEEPALIVE_INCLUDE_DIRS}
    ${SAILFISH_SECRETS_INCLUDE_DIRS}
    ${OPENSSL_CRYPTO_INCLUDE_DIRS}
)

target_link_libraries(harbour_ma_core PUBLIC
    Qt5::Core
    Qt5::Network
    Qt5::Gui
    Qt5::Qml
    Qt5::Quick
    Qt5::WebSockets
    Qt5::Multimedia
    Qt5::DBus
    Qt5::Concurrent
    opus
    ${KEEPALIVE_LDFLAGS}
    ${SAILFISH_SECRETS_LDFLAGS}
    ${OPENSSL_CRYPTO_LDFLAGS}
)

target_compile_options(harbour_ma_core PRIVATE
    -Wall
    -Wextra
)

add_executable(${PROJECT_NAME}
    src/main.cpp
)

target_compile_definitions(${PROJECT_NAME} PRIVATE
    $<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:QT_QML_DEBUG>
)

target_include_directories(${PROJECT_NAME} PRIVATE
    ${SAILFISH_INCLUDE_DIRS}
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    harbour_ma_core
    ${SAILFISH_LDFLAGS}
)

install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(DIRECTORY qml
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/${PROJECT_NAME}
)
install(FILES ${PROJECT_NAME}.desktop
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/applications
)
foreach(_icon_size 86x86 108x108 128x128 172x172)
    install(FILES icons/${_icon_size}/${PROJECT_NAME}.png
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/${_icon_size}/apps
    )
endforeach()

if(BUILD_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()
