#pragma once

#include <QDateTime>
#include <QFileInfo>
#include <QString>
#include <string>

// Identifies a downloaded archive without reading it: "<lower case file name>|<size>|<modified time in ms>".
// Empty when the file does not exist. A changed file (a new download with the same name) gets a new stamp.
[[nodiscard]] inline std::string archiveStamp(const QString& path)
{
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        return {};
    }
    return info.fileName().toLower().toStdString() + "|" + std::to_string(info.size()) + "|"
        + std::to_string(info.lastModified().toMSecsSinceEpoch());
}
