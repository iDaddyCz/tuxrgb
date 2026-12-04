cmake_minimum_required(VERSION 3.21)
project(tuxrgb VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network DBus Qml Quick QuickControls2 Svg Bluetooth)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3)

qt_add_executable(tuxrgb
    src/main.cpp
    src/core/config.cpp src/core/config.h
    src/core/device.cpp src/core/device.h
    src/core/devicemanager.cpp src/core/devicemanager.h
    src/core/groups.cpp src/core/groups.h
    src/core/driver.h src/core/net.h
    src/core/mdns.cpp src/core/mdns.h
    src/core/digestauth.cpp src/core/digestauth.h
    src/drivers/govee.cpp src/drivers/govee.h
    src/drivers/goveeble.cpp src/drivers/goveeble.h
    src/drivers/hue.cpp src/drivers/hue.h
    src/drivers/huescenes.cpp src/drivers/huescenes.h
    src/drivers/hueentertainment.cpp src/drivers/hueentertainment.h
    src/drivers/huestream.cpp src/drivers/huestream.h
    src/drivers/wled.cpp src/drivers/wled.h
    src/drivers/lifx.cpp src/drivers/lifx.h
    src/drivers/wiz.cpp src/drivers/wiz.h
    src/drivers/yeelight.cpp src/drivers/yeelight.h
    src/drivers/shelly.cpp src/drivers/shelly.h
    src/drivers/homeassistant.cpp src/drivers/homeassistant.h
    src/drivers/openrgb.cpp src/drivers/openrgb.h
    src/drivers/mcpclient.cpp src/drivers/mcpclient.h
    src/drivers/goveecloud.cpp src/drivers/goveecloud.h
    src/drivers/lifxcloud.cpp src/drivers/lifxcloud.h
    src/api/httpserver.cpp src/api/httpserver.h
    src/api/lightjson.cpp src/api/lightjson.h
    src/api/mcpserver.cpp src/api/mcpserver.h
    src/api/apiserver.cpp src/api/apiserver.h
    src/api/mcpstdio.cpp src/api/mcpstdio.h
    src/sync/portalcapture.cpp src/sync/portalcapture.h
    src/sync/audiocapture.cpp src/sync/audiocapture.h
    src/sync/syncengine.cpp src/sync/syncengine.h
    src/sync/syncprofiles.cpp src/sync/syncprofiles.h
    src/app/app.cpp src/app/app.h
    src/app/cli.cpp src/app/cli.h
    src/app/screenpreview.h
    resources.qrc
)
target_include_directories(tuxrgb PRIVATE src)
target_compile_definitions(tuxrgb PRIVATE TUXRGB_VERSION="${PROJECT_VERSION}")
target_compile_options(tuxrgb PRIVATE -Wall -Wextra)
target_link_libraries(tuxrgb PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::DBus Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Svg Qt6::Bluetooth
    PkgConfig::PIPEWIRE)

# Checks that need no lights: HueStream packets, Digest answers (RFC 7616 examples), and on request
# a live Digest login against a test server and a DTLS PSK handshake (see tests/selftest.cpp).
option(TUXRGB_TESTS "Build the tuxrgb-selftest program" OFF)
if(TUXRGB_TESTS)
    qt_add_executable(tuxrgb-selftest tests/selftest.cpp
        src/core/digestauth.cpp src/core/digestauth.h src/drivers/huestream.cpp src/drivers/huestream.h)
    target_include_directories(tuxrgb-selftest PRIVATE src)
    target_compile_options(tuxrgb-selftest PRIVATE -Wall -Wextra)
    target_link_libraries(tuxrgb-selftest PRIVATE Qt6::Core Qt6::Network)
    enable_testing()
    add_test(NAME selftest COMMAND tuxrgb-selftest)
endif()

include(GNUInstallDirs)
install(TARGETS tuxrgb RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES packaging/cz.idaddy.TuxRGB.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES packaging/cz.idaddy.TuxRGB.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
configure_file(packaging/cz.idaddy.TuxRGB.service.in cz.idaddy.TuxRGB.service @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/cz.idaddy.TuxRGB.service DESTINATION ${CMAKE_INSTALL_DATADIR}/dbus-1/services)
install(FILES data/cz.idaddy.TuxRGB.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
