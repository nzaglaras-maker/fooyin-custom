# YouTube source: search YouTube and play YouTube audio through yt-dlp (external executable)
create_fooyin_plugin_internal(
    youtube
    DEPENDS #
        Fooyin::Core
        Fooyin::Gui
        Qt6::Concurrent
    SOURCES
        youtubedownloader.cpp
        youtubedownloader.h
        youtubeinput.cpp
        youtubeinput.h
        youtubepage.cpp
        youtubepage.h
        youtubeplugin.cpp
        youtubeplugin.h
        youtubeutils.cpp
        youtubeutils.h
        youtubewidget.cpp
        youtubewidget.h
)
