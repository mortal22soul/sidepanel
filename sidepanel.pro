QT += core gui qml quick quickcontrols2 network
CONFIG += c++20 link_pkgconfig
PKGCONFIG += wayland-client libmicrohttpd libqrencode openssl avahi-client
LIBS += -ldatachannel
TEMPLATE = app
TARGET = sidepanel

SOURCES += src/main.cpp src/backend.cpp src/capture.cpp src/viewer.cpp src/theme.cpp src/pairing.cpp src/hostcontrol.cpp
HEADERS += src/backend.h src/capture.h src/viewer.h src/theme.h src/touch.h src/pairing.h src/hostcontrol.h
RESOURCES += src/resources.qrc

PROTOCOLS = $$system(pkg-config --variable=pkgdatadir wayland-protocols)/staging
CAPTURE_XML = $$PROTOCOLS/ext-image-copy-capture/ext-image-copy-capture-v1.xml
SOURCE_XML = $$PROTOCOLS/ext-image-capture-source/ext-image-capture-source-v1.xml
FOREIGN_TOPLEVEL_XML = $$PROTOCOLS/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml
WAYLAND_XML = $$CAPTURE_XML $$SOURCE_XML $$FOREIGN_TOPLEVEL_XML \
    $$PWD/protocols/wlr-virtual-pointer-unstable-v1.xml
INCLUDEPATH += $$OUT_PWD

protocol_header.input = WAYLAND_XML
protocol_header.output = ${QMAKE_FILE_BASE}-client.h
protocol_header.commands = wayland-scanner client-header ${QMAKE_FILE_IN} ${QMAKE_FILE_OUT}
protocol_header.variable_out = HEADERS
protocol_header.CONFIG += target_predeps

protocol_code.input = WAYLAND_XML
protocol_code.output = ${QMAKE_FILE_BASE}-protocol.c
protocol_code.commands = wayland-scanner private-code ${QMAKE_FILE_IN} ${QMAKE_FILE_OUT}
protocol_code.variable_out = SOURCES
protocol_code.CONFIG += target_predeps
QMAKE_EXTRA_COMPILERS += protocol_header protocol_code
capture_object.depends = ext-image-copy-capture-v1-client.h ext-image-capture-source-v1-client.h \
    wlr-virtual-pointer-unstable-v1-client.h
capture_object.target = capture.o
QMAKE_EXTRA_TARGETS += capture_object
