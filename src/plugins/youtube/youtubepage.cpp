/*
 * Fooyin
 * Copyright © 2026
 *
 * Fooyin is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Fooyin is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Fooyin.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "youtubepage.h"

#include <utils/settings/settingsmanager.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin::YouTube {
void loadConfig(SettingsManager* settings)
{
    Config cfg;
    cfg.ytdlpPath        = settings->fileValue(YtdlpPathSetting, QString{}).toString();
    cfg.format           = settings->fileValue(FormatSetting, QString::fromLatin1(DefaultFormat)).toString();
    cfg.extraArgs        = settings->fileValue(ExtraArgsSetting, QString{}).toString();
    cfg.searchResults    = std::clamp(settings->fileValue(SearchResultsSetting, DefaultSearchResults).toInt(), 1, 1000);
    cfg.splitArtistTitle = settings->fileValue(SplitTitleSetting, true).toBool();
    cfg.fetchDetails     = settings->fileValue(FetchDetailsSetting, true).toBool();
    cfg.loginBrowser     = settings->fileValue(LoginBrowserSetting, QString{}).toString();
    cfg.loginProfile     = settings->fileValue(LoginProfileSetting, QString{}).toString();
    cfg.cookiesFile      = settings->fileValue(CookiesFileSetting, QString{}).toString();
    cfg.audioDir         = settings->fileValue(AudioDirSetting, QString{}).toString();
    cfg.videoDir         = settings->fileValue(VideoDirSetting, QString{}).toString();
    cfg.audioFormat  = settings->fileValue(AudioFormatSetting, QString::fromLatin1(DefaultAudioFormat)).toString();
    cfg.videoQuality = settings->fileValue(VideoQualitySetting, QString::fromLatin1(DefaultVideoQuality)).toString();
    cfg.videoStreamQuality
        = settings->fileValue(VideoStreamQualitySetting, QString::fromLatin1(DefaultVideoStreamQuality)).toString();
    cfg.videoSyncOffsetMs = std::clamp(settings->fileValue(VideoSyncOffsetSetting, 0).toInt(), -5000, 5000);
    cfg.subtitleLanguage  = settings->fileValue(SubtitleLanguageSetting, QString{}).toString();
    setConfig(cfg);
}

class YouTubePageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    explicit YouTubePageWidget(SettingsManager* settings);

    void load() override;
    void apply() override;
    void reset() override;

private:
    void testYtdlp();
    void testLogin();
    [[nodiscard]] Config pageConfig() const;

    SettingsManager* m_settings;
    QComboBox* m_browser;
    QLineEdit* m_profile;
    QLineEdit* m_cookiesFile;
    QPushButton* m_testLogin;
    QLabel* m_loginResult;
    QPointer<QProcess> m_loginProcess;
    QLineEdit* m_path;
    QLabel* m_testResult;
    QLineEdit* m_format;
    QLineEdit* m_extraArgs;
    QSpinBox* m_searchResults;
    QCheckBox* m_splitTitle;
    QCheckBox* m_fetchDetails;
    QLineEdit* m_audioDir;
    QLineEdit* m_videoDir;
    QComboBox* m_audioFormat;
    QComboBox* m_videoQuality;
    QComboBox* m_videoStreamQuality;
    QSpinBox* m_videoSyncOffset;
    QComboBox* m_subtitleLanguage;
};

YouTubePageWidget::YouTubePageWidget(SettingsManager* settings)
    : m_settings{settings}
    , m_browser{new QComboBox(this)}
    , m_profile{new QLineEdit(this)}
    , m_cookiesFile{new QLineEdit(this)}
    , m_testLogin{new QPushButton(tr("Test &login"), this)}
    , m_loginResult{new QLabel(this)}
    , m_path{new QLineEdit(this)}
    , m_testResult{new QLabel(this)}
    , m_format{new QLineEdit(this)}
    , m_extraArgs{new QLineEdit(this)}
    , m_searchResults{new QSpinBox(this)}
    , m_splitTitle{new QCheckBox(tr("Split \"Artist - Title\" video titles into artist and title"), this)}
    , m_fetchDetails{new QCheckBox(tr("Load full details for results (likes, upload date, audio quality…)"), this)}
    , m_audioDir{new QLineEdit(this)}
    , m_videoDir{new QLineEdit(this)}
    , m_audioFormat{new QComboBox(this)}
    , m_videoQuality{new QComboBox(this)}
    , m_videoStreamQuality{new QComboBox(this)}
    , m_videoSyncOffset{new QSpinBox(this)}
    , m_subtitleLanguage{new QComboBox(this)}
{
    auto* ytdlpGroup  = new QGroupBox(tr("yt-dlp"), this);
    auto* ytdlpLayout = new QGridLayout(ytdlpGroup);

    m_path->setPlaceholderText(tr("Automatic (PATH, %1)").arg(QDir::toNativeSeparators(QDir::homePath() + "/bin"_L1)));
    auto* browse = new QPushButton(tr("&Browse…"), this);
    auto* test   = new QPushButton(tr("&Test"), this);
    m_testResult->setWordWrap(true);
    m_testResult->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* pathRow = new QHBoxLayout();
    pathRow->addWidget(m_path, 1);
    pathRow->addWidget(browse);
    pathRow->addWidget(test);

    m_format->setPlaceholderText(QString::fromLatin1(DefaultFormat));
    m_format->setToolTip(tr("yt-dlp format selector for the audio stream, e.g. bestaudio, bestaudio[ext=m4a] or "
                            "bestaudio[acodec=opus]"));
    m_extraArgs->setPlaceholderText(tr("e.g. --cookies-from-browser firefox"));
    m_extraArgs->setToolTip(tr("Extra command line arguments passed to every yt-dlp call"));
    m_searchResults->setRange(1, 1000);

    int row{0};
    ytdlpLayout->addWidget(new QLabel(tr("Executable") + u":"_s, this), row, 0);
    ytdlpLayout->addLayout(pathRow, row++, 1);
    ytdlpLayout->addWidget(m_testResult, row++, 1);
    ytdlpLayout->addWidget(new QLabel(tr("Audio format") + u":"_s, this), row, 0);
    ytdlpLayout->addWidget(m_format, row++, 1);
    ytdlpLayout->addWidget(new QLabel(tr("Extra arguments") + u":"_s, this), row, 0);
    ytdlpLayout->addWidget(m_extraArgs, row++, 1);
    ytdlpLayout->setColumnStretch(1, 1);

    auto* resultsGroup  = new QGroupBox(tr("Search && metadata"), this);
    auto* resultsLayout = new QGridLayout(resultsGroup);
    resultsLayout->addWidget(new QLabel(tr("Search results per page") + u":"_s, this), 0, 0);
    resultsLayout->addWidget(m_searchResults, 0, 1);
    resultsLayout->addWidget(m_splitTitle, 1, 0, 1, 3);
    m_fetchDetails->setToolTip(tr("Runs yt-dlp for each result in the background (about a second or two per video). "
                                  "Playing a result afterwards also starts faster."));
    resultsLayout->addWidget(m_fetchDetails, 2, 0, 1, 3);
    resultsLayout->setColumnStretch(2, 1);

    // YouTube account, for age-restricted videos
    auto* loginGroup  = new QGroupBox(tr("YouTube account (age-restricted videos)"), this);
    auto* loginLayout = new QGridLayout(loginGroup);

    m_browser->addItem(tr("Not signed in"), QString{});
    for(const auto& [id, name] : loginBrowsers()) {
        m_browser->addItem(name, id);
    }
    m_profile->setPlaceholderText(tr("Default / most recently used profile"));
    m_profile->setToolTip(tr("Browser profile name or folder, if you use more than one"));
    m_cookiesFile->setPlaceholderText(tr("Optional: cookies.txt exported from youtube.com (used instead of the browser)"));
    auto* browseCookies = new QPushButton(tr("B&rowse…"), this);
    m_loginResult->setWordWrap(true);
    m_loginResult->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* loginHelp = new QLabel(
        tr("Sign in to YouTube (with an age-verified account) in one of your browsers, then pick that browser here. "
           "yt-dlp reuses that browser's YouTube session; fooyin never sees your password.\n"
           "Firefox-based browsers (LibreWolf, Firefox) work best. Chrome, Edge and Opera on Windows often lock or "
           "encrypt their cookies so yt-dlp cannot read them; if so, close that browser first, or export a "
           "cookies.txt for youtube.com with a browser extension and choose it below."),
        this);
    loginHelp->setWordWrap(true);

    auto* cookiesRow = new QHBoxLayout();
    cookiesRow->addWidget(m_cookiesFile, 1);
    cookiesRow->addWidget(browseCookies);

    int loginRow{0};
    loginLayout->addWidget(loginHelp, loginRow++, 0, 1, 3);
    loginLayout->addWidget(new QLabel(tr("Use login from") + u":"_s, this), loginRow, 0);
    loginLayout->addWidget(m_browser, loginRow, 1);
    loginLayout->addWidget(m_testLogin, loginRow++, 2);
    loginLayout->addWidget(new QLabel(tr("Profile") + u":"_s, this), loginRow, 0);
    loginLayout->addWidget(m_profile, loginRow++, 1, 1, 2);
    loginLayout->addWidget(new QLabel(tr("Cookies file") + u":"_s, this), loginRow, 0);
    loginLayout->addLayout(cookiesRow, loginRow++, 1, 1, 2);
    loginLayout->addWidget(m_loginResult, loginRow++, 1, 1, 2);
    loginLayout->setColumnStretch(1, 1);

    QObject::connect(browseCookies, &QPushButton::clicked, this, [this]() {
        const QString file = QFileDialog::getOpenFileName(this, tr("Select cookies file"), m_cookiesFile->text(),
                                                          tr("Cookies") + u" (*.txt);;"_s + tr("All files") + u" (*)"_s);
        if(!file.isEmpty()) {
            m_cookiesFile->setText(QDir::toNativeSeparators(file));
        }
    });
    QObject::connect(m_testLogin, &QPushButton::clicked, this, &YouTubePageWidget::testLogin);

    // Downloads
    auto* downloadGroup  = new QGroupBox(tr("Downloads"), this);
    auto* downloadLayout = new QGridLayout(downloadGroup);

    const Config defaults;
    m_audioDir->setPlaceholderText(QDir::toNativeSeparators(audioDownloadDir(defaults)));
    m_videoDir->setPlaceholderText(QDir::toNativeSeparators(videoDownloadDir(defaults)));

    m_audioFormat->addItem(tr("MP3 (best quality)"), u"mp3"_s);
    m_audioFormat->addItem(tr("M4A / AAC"), u"m4a"_s);
    m_audioFormat->addItem(tr("Opus"), u"opus"_s);
    m_audioFormat->addItem(tr("FLAC (lossless container, not better quality)"), u"flac"_s);
    m_audioFormat->addItem(tr("WAV (uncompressed, large files)"), u"wav"_s);
    m_audioFormat->addItem(tr("Original (no conversion)"), u"best"_s);

    m_videoQuality->addItem(tr("Best available"), u"best"_s);
    for(const int height : {2160, 1440, 1080, 720, 480, 360}) {
        m_videoQuality->addItem(tr("Up to %1p").arg(height), QString::number(height));
    }
    m_videoStreamQuality->addItem(tr("Best available"), u"best"_s);
    for(const int height : {2160, 1440, 1080, 720, 480, 360, 240}) {
        m_videoStreamQuality->addItem(tr("Up to %1p").arg(height), QString::number(height));
    }
    m_videoStreamQuality->setToolTip(
        tr("Quality of the video shown in the YouTube Video panel and pop-up player while a YouTube track plays"));

    const auto addFolderRow = [this, downloadLayout](int row, const QString& label, QLineEdit* edit) {
        auto* browseDir = new QPushButton(tr("Browse…"), this);
        auto* dirRow    = new QHBoxLayout();
        dirRow->addWidget(edit, 1);
        dirRow->addWidget(browseDir);
        downloadLayout->addWidget(new QLabel(label + u":"_s, this), row, 0);
        downloadLayout->addLayout(dirRow, row, 1);
        QObject::connect(browseDir, &QPushButton::clicked, this, [this, edit]() {
            const QString start = edit->text().isEmpty() ? edit->placeholderText() : edit->text();
            const QString dir   = QFileDialog::getExistingDirectory(this, tr("Select folder"), start);
            if(!dir.isEmpty()) {
                edit->setText(QDir::toNativeSeparators(dir));
            }
        });
    };

    int downloadRow{0};
    addFolderRow(downloadRow++, tr("Audio folder"), m_audioDir);
    downloadLayout->addWidget(new QLabel(tr("Audio format") + u":"_s, this), downloadRow, 0);
    downloadLayout->addWidget(m_audioFormat, downloadRow++, 1, Qt::AlignLeft);
    addFolderRow(downloadRow++, tr("Video folder"), m_videoDir);
    downloadLayout->addWidget(new QLabel(tr("Video quality") + u":"_s, this), downloadRow, 0);
    downloadLayout->addWidget(m_videoQuality, downloadRow++, 1, Qt::AlignLeft);
    downloadLayout->addWidget(new QLabel(tr("Playback video quality") + u":"_s, this), downloadRow, 0);
    downloadLayout->addWidget(m_videoStreamQuality, downloadRow++, 1, Qt::AlignLeft);
    m_videoSyncOffset->setRange(-5000, 5000);
    m_videoSyncOffset->setSingleStep(50);
    m_videoSyncOffset->setSuffix(tr(" ms"));
    m_videoSyncOffset->setToolTip(tr("If the picture runs ahead of the sound, increase this to delay the video; "
                                     "if it lags behind, use a negative value"));
    downloadLayout->addWidget(new QLabel(tr("Video delay") + u":"_s, this), downloadRow, 0);
    downloadLayout->addWidget(m_videoSyncOffset, downloadRow++, 1, Qt::AlignLeft);
    m_subtitleLanguage->addItem(tr("Off"), QString{});
    for(const auto& [code, name] : std::initializer_list<std::pair<QString, QString>>{
            {u"en"_s, tr("English")},    {u"es"_s, tr("Spanish")},   {u"fr"_s, tr("French")},
            {u"de"_s, tr("German")},     {u"it"_s, tr("Italian")},   {u"pt"_s, tr("Portuguese")},
            {u"nl"_s, tr("Dutch")},      {u"el"_s, tr("Greek")},     {u"ru"_s, tr("Russian")},
            {u"ja"_s, tr("Japanese")},   {u"ko"_s, tr("Korean")},    {u"zh"_s, tr("Chinese")},
            {u"*"_s, tr("Any (first available)")}}) {
        m_subtitleLanguage->addItem(name, code);
    }
    m_subtitleLanguage->setToolTip(tr("Subtitles shown under the YouTube video by default (uploaded subtitles are "
                                      "preferred over YouTube's automatic captions). Change them per video by "
                                      "right-clicking the video."));
    downloadLayout->addWidget(new QLabel(tr("Subtitles") + u":"_s, this), downloadRow, 0);
    downloadLayout->addWidget(m_subtitleLanguage, downloadRow++, 1, Qt::AlignLeft);
    auto* downloadHelp = new QLabel(tr("Videos are saved as MP4. Converting and merging use FFmpeg, which yt-dlp "
                                       "looks for next to itself or on PATH."),
                                    this);
    downloadHelp->setWordWrap(true);
    downloadLayout->addWidget(downloadHelp, downloadRow++, 0, 1, 2);
    downloadLayout->setColumnStretch(1, 1);

    auto* info = new QLabel(
        tr("Add the YouTube tab to your layout in layout editing mode (Internet → YouTube), or open it from "
           "File → YouTube…. Videos are stored as "
           "foo_youtube links (fy+https://www.youtube.com/watch?v=…), and the audio stream is looked up with yt-dlp "
           "each time a track starts, since YouTube stream links expire.\n"
           "If playback stops working, update yt-dlp (yt-dlp -U)."),
        this);
    info->setWordWrap(true);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(ytdlpGroup);
    layout->addWidget(loginGroup);
    layout->addWidget(resultsGroup);
    layout->addWidget(downloadGroup);
    layout->addWidget(info);
    layout->addStretch();

    QObject::connect(browse, &QPushButton::clicked, this, [this]() {
        const QString file = QFileDialog::getOpenFileName(this, tr("Select yt-dlp"), m_path->text(),
#ifdef Q_OS_WIN
                                                          tr("Programs") + u" (*.exe)"_s
#else
                                                          {}
#endif
        );
        if(!file.isEmpty()) {
            m_path->setText(QDir::toNativeSeparators(file));
        }
    });
    QObject::connect(test, &QPushButton::clicked, this, &YouTubePageWidget::testYtdlp);
}

void YouTubePageWidget::testYtdlp()
{
    Config cfg    = config();
    cfg.ytdlpPath = m_path->text().trimmed();
    const Config previous = config();
    setConfig(cfg);
    const QString program = ytdlpExecutable();
    setConfig(previous);

    QProcess process;
    configureProcess(process);
    process.start(program, {u"--version"_s});
    if(!process.waitForStarted(10000) || !process.waitForFinished(30000)) {
        m_testResult->setText(tr("Could not run %1: %2").arg(QDir::toNativeSeparators(program), process.errorString()));
        return;
    }
    const QString version = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    m_testResult->setText(tr("Found yt-dlp %1 at %2").arg(version, QDir::toNativeSeparators(program)));
}

Config YouTubePageWidget::pageConfig() const
{
    Config cfg       = config();
    cfg.ytdlpPath    = m_path->text().trimmed();
    cfg.extraArgs    = m_extraArgs->text().trimmed();
    cfg.loginBrowser = m_browser->currentData().toString();
    cfg.loginProfile = m_profile->text().trimmed();
    cfg.cookiesFile  = m_cookiesFile->text().trimmed();
    return cfg;
}

void YouTubePageWidget::testLogin()
{
    if(m_loginProcess) {
        return;
    }

    const Config cfg        = pageConfig();
    const QStringList login = loginArgs(cfg);
    if(login.isEmpty()) {
        m_loginResult->setText(tr("Choose a browser or a cookies file first."));
        return;
    }

    const Config previous = config();
    setConfig(cfg);
    const QString program = ytdlpExecutable();
    setConfig(previous);

    // Your watch history needs a signed-in account; only whether it can be read is checked
    QStringList args{u"--no-warnings"_s, u"--no-update"_s, u"--flat-playlist"_s, u"--playlist-items"_s, u"1"_s,
                     u"--print"_s, u"id"_s};
    args.append(login);
    if(!cfg.extraArgs.isEmpty()) {
        args.append(QProcess::splitCommand(cfg.extraArgs));
    }
    args << u":ythistory"_s;

    m_loginProcess = new QProcess(this);
    configureProcess(*m_loginProcess);
    m_testLogin->setEnabled(false);
    m_loginResult->setText(tr("Checking YouTube login…"));

    QObject::connect(m_loginProcess, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
        const QByteArray out    = m_loginProcess->readAllStandardOutput().trimmed();
        const QByteArray errors = m_loginProcess->readAllStandardError();
        m_loginProcess->deleteLater();
        m_testLogin->setEnabled(true);

        if(status == QProcess::NormalExit && exitCode == 0 && !out.isEmpty()) {
            m_loginResult->setText(tr("Signed in: yt-dlp can use your YouTube account. Press Apply to save."));
            return;
        }
        QString error = errorFromOutput(errors);
        if(error.isEmpty() || out.isEmpty()) {
            error = error.isEmpty() ? tr("YouTube did not accept the login (not signed in?)") : error;
        }
        m_loginResult->setText(tr("Not signed in: %1").arg(error));
    });
    QObject::connect(m_loginProcess, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if(error == QProcess::FailedToStart) {
            m_loginResult->setText(tr("Could not run yt-dlp: %1").arg(m_loginProcess->errorString()));
            m_loginProcess->deleteLater();
            m_testLogin->setEnabled(true);
        }
    });

    m_loginProcess->start(program, args, QIODevice::ReadOnly);
}

void YouTubePageWidget::load()
{
    const QString browser = m_settings->fileValue(LoginBrowserSetting, QString{}).toString();
    m_browser->setCurrentIndex(std::max(0, m_browser->findData(browser)));
    m_profile->setText(m_settings->fileValue(LoginProfileSetting, QString{}).toString());
    m_cookiesFile->setText(QDir::toNativeSeparators(m_settings->fileValue(CookiesFileSetting, QString{}).toString()));

    m_path->setText(QDir::toNativeSeparators(m_settings->fileValue(YtdlpPathSetting, QString{}).toString()));
    m_format->setText(m_settings->fileValue(FormatSetting, QString::fromLatin1(DefaultFormat)).toString());
    m_extraArgs->setText(m_settings->fileValue(ExtraArgsSetting, QString{}).toString());
    m_searchResults->setValue(m_settings->fileValue(SearchResultsSetting, DefaultSearchResults).toInt());
    m_splitTitle->setChecked(m_settings->fileValue(SplitTitleSetting, true).toBool());
    m_fetchDetails->setChecked(m_settings->fileValue(FetchDetailsSetting, true).toBool());
    m_testResult->setText(tr("Using: %1").arg(QDir::toNativeSeparators(ytdlpExecutable())));

    m_audioDir->setText(QDir::toNativeSeparators(m_settings->fileValue(AudioDirSetting, QString{}).toString()));
    m_videoDir->setText(QDir::toNativeSeparators(m_settings->fileValue(VideoDirSetting, QString{}).toString()));
    const QString audioFormat
        = m_settings->fileValue(AudioFormatSetting, QString::fromLatin1(DefaultAudioFormat)).toString();
    m_audioFormat->setCurrentIndex(std::max(0, m_audioFormat->findData(audioFormat)));
    const QString videoQuality
        = m_settings->fileValue(VideoQualitySetting, QString::fromLatin1(DefaultVideoQuality)).toString();
    m_videoQuality->setCurrentIndex(std::max(0, m_videoQuality->findData(videoQuality)));
    const QString streamQuality
        = m_settings->fileValue(VideoStreamQualitySetting, QString::fromLatin1(DefaultVideoStreamQuality)).toString();
    m_videoStreamQuality->setCurrentIndex(std::max(0, m_videoStreamQuality->findData(streamQuality)));
    m_videoSyncOffset->setValue(m_settings->fileValue(VideoSyncOffsetSetting, 0).toInt());
    m_subtitleLanguage->setCurrentIndex(
        std::max(0, m_subtitleLanguage->findData(m_settings->fileValue(SubtitleLanguageSetting, QString{}).toString())));
}

void YouTubePageWidget::apply()
{
    m_settings->fileSet(YtdlpPathSetting, m_path->text().trimmed());
    m_settings->fileSet(FormatSetting, m_format->text().trimmed().isEmpty() ? QString::fromLatin1(DefaultFormat)
                                                                            : m_format->text().trimmed());
    m_settings->fileSet(ExtraArgsSetting, m_extraArgs->text().trimmed());
    m_settings->fileSet(SearchResultsSetting, m_searchResults->value());
    m_settings->fileSet(SplitTitleSetting, m_splitTitle->isChecked());
    m_settings->fileSet(FetchDetailsSetting, m_fetchDetails->isChecked());
    m_settings->fileSet(LoginBrowserSetting, m_browser->currentData().toString());
    m_settings->fileSet(LoginProfileSetting, m_profile->text().trimmed());
    m_settings->fileSet(CookiesFileSetting, m_cookiesFile->text().trimmed());
    m_settings->fileSet(AudioDirSetting, m_audioDir->text().trimmed());
    m_settings->fileSet(VideoDirSetting, m_videoDir->text().trimmed());
    m_settings->fileSet(AudioFormatSetting, m_audioFormat->currentData().toString());
    m_settings->fileSet(VideoQualitySetting, m_videoQuality->currentData().toString());
    m_settings->fileSet(VideoStreamQualitySetting, m_videoStreamQuality->currentData().toString());
    m_settings->fileSet(VideoSyncOffsetSetting, m_videoSyncOffset->value());
    m_settings->fileSet(SubtitleLanguageSetting, m_subtitleLanguage->currentData().toString());
    loadConfig(m_settings);
}

void YouTubePageWidget::reset()
{
    m_settings->fileRemove(YtdlpPathSetting);
    m_settings->fileRemove(FormatSetting);
    m_settings->fileRemove(ExtraArgsSetting);
    m_settings->fileRemove(SearchResultsSetting);
    m_settings->fileRemove(SplitTitleSetting);
    m_settings->fileRemove(FetchDetailsSetting);
    m_settings->fileRemove(LoginBrowserSetting);
    m_settings->fileRemove(LoginProfileSetting);
    m_settings->fileRemove(CookiesFileSetting);
    m_settings->fileRemove(AudioDirSetting);
    m_settings->fileRemove(VideoDirSetting);
    m_settings->fileRemove(AudioFormatSetting);
    m_settings->fileRemove(VideoQualitySetting);
    m_settings->fileRemove(VideoStreamQualitySetting);
    m_settings->fileRemove(VideoSyncOffsetSetting);
    m_settings->fileRemove(SubtitleLanguageSetting);
    loadConfig(m_settings);
}

YouTubePage::YouTubePage(SettingsManager* settings, QObject* parent)
    : SettingsPage{settings->settingsDialog(), parent}
{
    setId(YouTubePageId);
    setName(tr("YouTube"));
    setCategory({tr("Playback"), tr("YouTube")});
    setWidgetCreator([settings] { return new YouTubePageWidget(settings); });
}
} // namespace Fooyin::YouTube

#include "moc_youtubepage.cpp"
#include "youtubepage.moc"
