# YouTube source: search YouTube and play YouTube audio through yt-dlp (external executable)
set(YOUTUBE_SOURCES
    youtubedownloader.cpp
    youtubedownloader.h
    youtubedownloadswidget.cpp
    youtubedownloadswidget.h
    youtubeinput.cpp
    youtubeinput.h
    youtubemusic.cpp
    youtubemusic.h
    youtubepage.cpp
    youtubepage.h
    youtubeplugin.cpp
    youtubeplugin.h
    youtubeutils.cpp
    youtubeutils.h
    youtubewidget.cpp
    youtubewidget.h
)
set(YOUTUBE_DEPENDS Fooyin::Core Fooyin::Gui Qt6::Concurrent Qt6::Network)

# The video panel and pop-up player need Qt Multimedia; without it the plugin is built audio-only
find_package(Qt6 QUIET COMPONENTS Multimedia MultimediaWidgets)
if(TARGET Qt6::Multimedia AND TARGET Qt6::MultimediaWidgets)
    list(APPEND YOUTUBE_SOURCES youtubevideo.cpp youtubevideo.h)
    list(APPEND YOUTUBE_DEPENDS Qt6::Multimedia Qt6::MultimediaWidgets)
    set(YOUTUBE_VIDEO ON)
else()
    message(STATUS "Qt Multimedia not found; building the YouTube plugin without video")
endif()

create_fooyin_plugin_internal(
    youtube
    DEPENDS #
        ${YOUTUBE_DEPENDS}
    SOURCES
        ${YOUTUBE_SOURCES}
)

if(YOUTUBE_VIDEO)
    target_compile_definitions(youtube PRIVATE FOOYIN_YOUTUBE_VIDEO)
    # The video follows the tempo DSPs through the DSP chain store, a core header outside the public include/ tree
    target_include_directories(youtube PRIVATE ${PROJECT_SOURCE_DIR}/src)
endif()
