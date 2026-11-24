#pragma once
#include <QObject>
#include <QString>

#include <functional>
#include <optional>
#include <string>

#include "fdl/media/Media.hpp"

namespace fdl {

class Engine;

// The GUI's door to the engine's media lookups (yt-dlp on the engine's probe threads,
// cached and shared with prefetches): results are handed over to the Qt thread.
class MediaResolver : public QObject {
    Q_OBJECT
public:
    using Callback = std::function<void(const std::optional<MediaInfo>& info, const QString& error)>;

    // The browser session the page was opened in; many sites only answer with it.
    struct Context {
        std::string referrer, userAgent;
        std::string cookiesJson;  // the browser's cookie list
    };

    MediaResolver(Engine& engine, QObject* parent = nullptr) : QObject(parent), engine_(engine) {}

    // `cb` runs on the Qt thread. `fresh`: ignore the cache (stream URLs expired).
    void resolve(const QString& url, const Context& ctx, Callback cb, bool fresh = false);
    // A video was seen on a page: look it up ahead of time, at background priority.
    void prefetch(const QString& url, const Context& ctx);

private:
    Engine& engine_;
};

}  // namespace fdl
