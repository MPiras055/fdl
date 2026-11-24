#include "fdl/service/media/MediaResolver.hpp"

#include <QPointer>

#include "fdl/engine/Engine.hpp"

namespace fdl {

namespace {
MediaContext toEngine(const MediaResolver::Context& c) { return {c.referrer, c.userAgent, c.cookiesJson}; }
}  // namespace

void MediaResolver::resolve(const QString& url, const Context& ctx, Callback cb, bool fresh) {
    QPointer<MediaResolver> self(this);
    engine_.lookupMedia(url.toStdString(), toEngine(ctx), fresh, [self, cb = std::move(cb)](const MediaLookupResult& r) {
        // On a probe thread (or here, if cached): over to the Qt thread, always asynchronously.
        QMetaObject::invokeMethod(
            self.data(),
            [self, cb, r] {
                if (self) cb(r.info, QString::fromStdString(r.error));
            },
            Qt::QueuedConnection);
    });
}

void MediaResolver::prefetch(const QString& url, const Context& ctx) {
    engine_.prefetchMedia(url.toStdString(), toEngine(ctx));
}

}  // namespace fdl
