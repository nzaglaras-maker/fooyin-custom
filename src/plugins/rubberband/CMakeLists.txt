# Rubber Band Library (time-stretching / pitch-shifting), installed by vcpkg via meson
find_path(RUBBERBAND_INCLUDE_DIR rubberband/RubberBandStretcher.h)
find_library(RUBBERBAND_LIBRARY NAMES rubberband rubberband-library)

if(NOT RUBBERBAND_INCLUDE_DIR OR NOT RUBBERBAND_LIBRARY)
    message(STATUS "Rubber Band not found; skipping rubberband plugin.")
    return()
endif()

add_library(RubberBand::RubberBand UNKNOWN IMPORTED)
set_target_properties(
    RubberBand::RubberBand PROPERTIES IMPORTED_LOCATION "${RUBBERBAND_LIBRARY}"
                                      INTERFACE_INCLUDE_DIRECTORIES "${RUBBERBAND_INCLUDE_DIR}"
)

create_fooyin_plugin_internal(
    rubberband
    DEPENDS #
        Fooyin::Core
        Fooyin::Gui
        RubberBand::RubberBand
    SOURCES
        rubberbanddsp.cpp
        rubberbanddsp.h
        rubberbandplugin.cpp
        rubberbandplugin.h
        rubberbandsettingswidget.cpp
        rubberbandsettingswidget.h
)
