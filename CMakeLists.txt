cmake_minimum_required(VERSION 3.16)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" _raw_app_version)
string(STRIP "${_raw_app_version}" APP_VERSION)
if(NOT APP_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "Invalid VERSION '${APP_VERSION}': expected MAJOR.MINOR.PATCH")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/VERSION"
)

project(harbour-spinfish VERSION "${APP_VERSION}" LANGUAGES C CXX)

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/AppVersion.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/AppVersion.h"
    @ONLY
)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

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
    LinguistTools
    REQUIRED
)

pkg_search_module(SAILFISH REQUIRED sailfishapp)
pkg_search_module(KEEPALIVE REQUIRED keepalive)
pkg_search_module(SAILFISH_SECRETS REQUIRED sailfishsecrets)
pkg_search_module(OPENSSL_CRYPTO REQUIRED libcrypto)
pkg_search_module(OPENSSL_SSL REQUIRED libssl)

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
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm")
    # Sailfish armv7hl targets compile unconditionally with -mfpu=neon; avoid
    # runtime /proc/cpuinfo fallback under Sailjail.
    set(OPUS_PRESUME_NEON ON CACHE BOOL "" FORCE)
endif()
add_subdirectory(third_party/opus EXCLUDE_FROM_ALL)
set_target_properties(opus PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Build vendored MPL-2.0 libdatachannel (with libjuice, usrsctp, plog) statically
# for WebRTC Remote Access without media/SRTP or built-in WebSocket client.
set(NO_MEDIA ON CACHE BOOL "" FORCE)
set(NO_WEBSOCKET ON CACHE BOOL "" FORCE)
set(NO_EXAMPLES ON CACHE BOOL "" FORCE)
set(NO_TESTS ON CACHE BOOL "" FORCE)
set(USE_GNUTLS OFF CACHE BOOL "" FORCE)
set(USE_MBEDTLS OFF CACHE BOOL "" FORCE)
set(USE_NICE OFF CACHE BOOL "" FORCE)
set(WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_DEPS_LIBS OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/libdatachannel EXCLUDE_FROM_ALL)
set_target_properties(datachannel-static PROPERTIES POSITION_INDEPENDENT_CODE ON)

set(BUILD_SHARED_LIBS "${_saved_build_shared}" CACHE BOOL "" FORCE)
set(BUILD_TESTING "${_saved_build_testing}" CACHE BOOL "" FORCE)

add_library(harbour_ma_core STATIC
    src/app/AppController.h
    src/app/AppController.cpp
    src/app/DebugLog.h
    src/app/DebugLog.cpp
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
    src/platform/SystemVolumeController.h
    src/platform/SystemVolumeController.cpp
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
    src/sendspin/WebRtcSendspinTransport.h
    src/sendspin/WebRtcSendspinTransport.cpp
    src/transport/DirectWsTransport.h
    src/transport/DirectWsTransport.cpp
    src/transport/IMaImageFetcher.h
    src/transport/IMaTransport.h
    src/transport/MaHttpClient.h
    src/transport/MaHttpClient.cpp
    src/transport/MaImageProvider.h
    src/transport/MaImageProvider.cpp
    src/transport/MaTransportRouter.h
    src/transport/MaTransportRouter.cpp
    src/transport/MdnsDiscovery.h
    src/transport/MdnsDiscovery.cpp
    src/transport/TlsUtils.h
    src/transport/WebRtcSession.h
    src/transport/WebRtcSession.cpp
    src/transport/WebRtcUtils.h
    src/transport/WebRtcUtils.cpp
)

target_include_directories(harbour_ma_core PUBLIC
    ${CMAKE_CURRENT_BINARY_DIR}/generated
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/dr_flac
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/opus/include
    ${KEEPALIVE_INCLUDE_DIRS}
    ${SAILFISH_SECRETS_INCLUDE_DIRS}
    ${OPENSSL_CRYPTO_INCLUDE_DIRS}
    ${OPENSSL_SSL_INCLUDE_DIRS}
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
    opus
    LibDataChannel::LibDataChannelStatic
    ${KEEPALIVE_LDFLAGS}
    ${SAILFISH_SECRETS_LDFLAGS}
    ${OPENSSL_CRYPTO_LDFLAGS}
    ${OPENSSL_SSL_LDFLAGS}
)

target_compile_options(harbour_ma_core PRIVATE
    -Wall
    -Wextra
    -fstack-protector-strong
)
target_compile_definitions(harbour_ma_core PRIVATE
    $<$<NOT:$<CONFIG:Debug>>:_FORTIFY_SOURCE=2>
)

file(GLOB TS_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/translations/${PROJECT_NAME}-*.ts"
)
set_source_files_properties(${TS_FILES} PROPERTIES
    OUTPUT_LOCATION "${CMAKE_CURRENT_BINARY_DIR}/translations"
)
qt5_add_translation(QM_FILES ${TS_FILES})

if(TARGET Qt5::lupdate)
    add_custom_target(update_translations
        COMMAND Qt5::lupdate -noobsolete -locations relative
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${CMAKE_CURRENT_SOURCE_DIR}/qml"
            -ts "${CMAKE_CURRENT_SOURCE_DIR}/translations/${PROJECT_NAME}.ts" ${TS_FILES}
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Updating translation source files (.ts) with lupdate"
        VERBATIM
    )
endif()

add_executable(${PROJECT_NAME}
    src/main.cpp
    ${QM_FILES}
)

target_compile_options(${PROJECT_NAME} PRIVATE
    -fstack-protector-strong
)
target_compile_definitions(${PROJECT_NAME} PRIVATE
    $<$<CONFIG:Debug>:QT_QML_DEBUG>
    $<$<NOT:$<CONFIG:Debug>>:_FORTIFY_SOURCE=2>
)
target_link_options(${PROJECT_NAME} PRIVATE
    -Wl,-z,relro,-z,now
    -Wl,-z,noexecstack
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
install(FILES ${QM_FILES}
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/${PROJECT_NAME}/translations
)
install(FILES ${PROJECT_NAME}.desktop
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/applications
)
install(FILES LICENSE third-party-licenses.txt
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/${PROJECT_NAME}
)
install(FILES third_party/opus/COPYING
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/${PROJECT_NAME}
    RENAME LICENSE.opus
)
install(FILES third_party/libdatachannel/LICENSE
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/${PROJECT_NAME}
    RENAME LICENSE.libdatachannel
)
install(FILES third_party/libdatachannel/deps/usrsctp/LICENSE.md
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/${PROJECT_NAME}
    RENAME LICENSE.usrsctp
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
