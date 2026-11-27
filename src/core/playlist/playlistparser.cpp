/*
 * Fooyin
 * Copyright © 2024, Luke Taylor <luket@pm.me>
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

#include <core/playlist/playlistparser.h>

#include <core/coresettings.h>
#include <utils/stringutils.h>

#include <QFileInfo>
#include <QUrl>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
Utils::DetectEncodingOptions detectEncodingOptions()
{
    const FySettings settings;
    return {.preferredFallbackEncoding
            = settings.value(QString::fromLatin1(Utils::PreferredFallbackEncodingSetting)).toString().toLatin1()};
}
} // namespace

size_t PlaylistParser::countEntries(QIODevice* /*device*/, const QString& /*filepath*/, const QDir& /*dir*/) const
{
    return 0;
}

bool PlaylistParser::canParse(const QByteArray& /*data*/, const QString& /*contentType*/, const QUrl& url) const
{
    const QString extension = QFileInfo{url.path()}.suffix().toLower();
    return !extension.isEmpty() && supportedExtensions().contains(extension, Qt::CaseInsensitive);
}

void Fooyin::PlaylistParser::savePlaylist(QIODevice* /*device*/, const QString& /*extension*/,
                                          const TrackList& /*tracks*/, const QDir& /*dir*/, PathType /*type*/,
                                          bool /*writeMetdata*/)
{ }

QString PlaylistParser::determineTrackPath(const QUrl& url, const QDir& dir, PathType type)
{
    if(!url.isLocalFile()) {
        return url.toString();
    }

    QString filepath = url.toLocalFile();

    if(type != PathType::Absolute && QDir::isAbsolutePath(filepath)) {
        const QString relative = dir.relativeFilePath(filepath);

        if(!relative.startsWith("../"_L1) || type == PathType::Relative) {
            return relative;
        }
    }

    return filepath;
}

QByteArray PlaylistParser::toUtf8(QIODevice* file)
{
    return Utils::decodeTextWithDetection(file->readAll(), detectEncodingOptions()).toUtf8();
}

namespace {
constexpr auto EntryWindowPrefix = "fy-entries="_L1;
}

QUrl PlaylistParser::withEntryWindow(const QUrl& url, size_t firstEntry, size_t maxEntries)
{
    QUrl windowed{url};
    windowed.setFragment(EntryWindowPrefix + QString::number(firstEntry) + u',' + QString::number(maxEntries));
    return windowed;
}

bool PlaylistParser::takeEntryWindow(QUrl& url, size_t& firstEntry, size_t& maxEntries)
{
    const QString fragment = url.fragment();
    if(!fragment.startsWith(EntryWindowPrefix)) {
        return false;
    }

    const QStringList parts = fragment.sliced(EntryWindowPrefix.size()).split(u',');
    bool firstOk{false};
    bool maxOk{false};
    const qulonglong first = parts.value(0).toULongLong(&firstOk);
    const qulonglong max   = parts.value(1).toULongLong(&maxOk);
    if(parts.size() != 2 || !firstOk || !maxOk) {
        return false;
    }

    url.setFragment({});
    firstEntry = static_cast<size_t>(first);
    maxEntries = static_cast<size_t>(max);
    return true;
}
} // namespace Fooyin
