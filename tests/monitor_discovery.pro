QT += core gui network
CONFIG += console c++17
CONFIG -= app_bundle debug_and_release
TARGET = monitor_discovery
INCLUDEPATH += ../app ../moonlight-common-c/moonlight-common-c/src
HEADERS += ../app/backend/nvhttp.h
SOURCES += monitor_discovery.cpp \
           ../app/backend/nvhttp.cpp \
           ../app/backend/nvcomputer.cpp \
           ../app/backend/nvaddress.cpp \
           ../app/backend/nvapp.cpp
