cmake_minimum_required(VERSION 3.20)
project(bb10_browser LANGUAGES CXX)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/arm/o.le-v7-g")

include(BB10Qt4)
qt4_wrap_cpp(MOC_SOURCES src/host.h src/devtools.h src/engine.h)
add_executable(bb10browser src/main.cpp src/host.cpp src/devtools.cpp src/engine.cpp ${MOC_SOURCES})
target_include_directories(bb10browser PRIVATE src)
target_link_libraries(bb10browser PRIVATE
    bbcascades bbcascadespickers bbdata bbsystem bb bbdevice screen
    QtDeclarative QtScript QtSvg QtSql sqlite3 z QtXmlPatterns
    QtGui QtNetwork socket QtCore crypto)
