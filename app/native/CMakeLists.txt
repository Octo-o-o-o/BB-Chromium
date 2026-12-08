cmake_minimum_required(VERSION 3.20)
project(bb10_browser LANGUAGES CXX)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/arm/o.le-v7-g")

include(BB10Qt4)
qt4_wrap_cpp(MOC_SOURCES src/host.h src/devtools.h src/engine.h src/proxycontroller.h src/keyboardinset.h src/i18n.h)
set(PROXY_SOURCES
    proxy/yaml_subset.cc
    proxy/subscription.cc
    proxy/crypto.cc
    proxy/shadowsocks.cc
    proxy/socks5.cc
    proxy/netcheck.cc)
add_executable(bb10browser
    src/main.cpp src/host.cpp src/devtools.cpp src/engine.cpp src/proxycontroller.cpp
    src/keyboardinset.cpp src/i18n.cpp
    ${PROXY_SOURCES} ${MOC_SOURCES})
target_include_directories(bb10browser PRIVATE src proxy)
target_link_libraries(bb10browser PRIVATE
    bbcascades bbcascadespickers bbdata bbsystem bb bbdevice bps screen
    QtDeclarative QtScript QtSvg QtSql sqlite3 z QtXmlPatterns
    QtGui QtNetwork socket QtCore crypto)
add_executable(bb10proxy proxy/sidecar_main.cc proxy/tls13.cc proxy/anytls.cc ${PROXY_SOURCES})
target_include_directories(bb10proxy PRIVATE proxy)
set_source_files_properties(${PROXY_SOURCES} proxy/sidecar_main.cc proxy/tls13.cc proxy/anytls.cc PROPERTIES COMPILE_FLAGS "-fno-use-cxa-atexit")
target_link_libraries(bb10proxy PRIVATE socket)
