# Host C++98 link check for precisely the experimental Symbian source set.
# Uses host APIs and is NOT an SDK, GCCE, SIS, RNG-provider or device test.
TEMPLATE = app
TARGET = openknot_direct_host_check
QT += core gui network
CONFIG += warn_on exceptions
CONFIG -= app_bundle
QMAKE_CXXFLAGS += -std=gnu++98
include(../symbian/direct_sources.pri)
