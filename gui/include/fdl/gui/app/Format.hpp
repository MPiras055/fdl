#pragma once
#include <QLocale>
#include <QString>

#include <cstdint>

namespace fdl {

inline QString humanSize(double bytes) {
    if (bytes < 0) return QStringLiteral("?");
    return QLocale().formattedDataSize(static_cast<qint64>(bytes), 1, QLocale::DataSizeTraditionalFormat);
}

inline QString humanSpeed(double bps) { return bps > 0 ? humanSize(bps) + QStringLiteral("/s") : QString(); }

inline QString humanDuration(double seconds) {
    if (seconds < 0) return {};
    auto s = static_cast<std::int64_t>(seconds);
    if (s < 60) return QStringLiteral("%1 s").arg(s);
    if (s < 3600) return QStringLiteral("%1 min %2 s").arg(s / 60).arg(s % 60);
    return QStringLiteral("%1 h %2 min").arg(s / 3600).arg((s % 3600) / 60);
}

}  // namespace fdl
