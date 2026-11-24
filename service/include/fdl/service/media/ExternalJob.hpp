#pragma once
#include <QObject>

#include "fdl/model/Download.hpp"

namespace fdl {

// A download the GUI drives itself instead of the engine (yt-dlp, media streams + ffmpeg).
// Reports progress as DownloadInfo, exactly like engine events.
class ExternalJob : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    virtual void start() = 0;
    virtual void stop() = 0;  // pause; start() continues
    virtual bool running() const = 0;
    // Stops for good; optionally deletes partial files (the finished file is the caller's).
    virtual void remove(bool deleteFiles) = 0;

signals:
    void updated(const fdl::DownloadInfo& info);
};

}  // namespace fdl
