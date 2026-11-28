# YouTube source: search YouTube and play YouTube audio through yt-dlp (external executable)
create_fooyin_plugin_internal(
    youtube
    DEPENDS #
        Fooyin::Core
        Fooyin::Gui
        Qt6::Concurrent
        Qt6::Network
    SOURCES
        youtubedownloader.cpp
        youtubedownloader.h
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
