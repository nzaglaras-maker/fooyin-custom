# BPM (aubio) and musical key (libkeyfinder) detection, installed by vcpkg
find_package(Aubio CONFIG QUIET)
find_package(KeyFinder CONFIG QUIET)

if(NOT TARGET Aubio::aubio OR NOT TARGET KeyFinder::keyfinder)
    message(STATUS "aubio or libkeyfinder not found; skipping keybpm plugin.")
    return()
endif()

create_fooyin_plugin_internal(
    keybpm
    DEPENDS #
        Fooyin::Core
        Fooyin::Gui
        Qt6::Concurrent
        Aubio::aubio
        KeyFinder::keyfinder
    SOURCES
        keybpmanalyser.cpp
        keybpmanalyser.h
        keybpmpage.cpp
        keybpmpage.h
        keybpmplugin.cpp
        keybpmplugin.h
)
