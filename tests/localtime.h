#ifndef LOCALTIME_H
#define LOCALTIME_H

#include <QDateTime>
#include <QTimeZone>
#include <QtGlobal>

#include <time.h>

// Log files carry UTC, the app works in local time. CI machines run in UTC, where mixing them up goes unnoticed:
// call this first in a test (no effect on Windows, which ignores TZ).
inline void useNonUtcTimeZone()
{
#ifdef Q_OS_UNIX
    qputenv("TZ", "CET-1");
    tzset();
#endif
}

// Local time of day, in ms, of a UTC time on 2024-01-01 (the date used in the sample files).
inline long localMs(int hour, int minute = 0, int second = 0, int ms = 0)
{
    const QDateTime utc = QDateTime::fromMSecsSinceEpoch(QDateTime::fromString("2024-01-01T00:00:00.000Z", Qt::ISODateWithMs).toMSecsSinceEpoch()
                                                         + ((hour * 60 + minute) * 60 + second) * 1000LL + ms);
    return utc.time().msecsSinceStartOfDay(); // fromMSecsSinceEpoch() is in local time
}

#endif // LOCALTIME_H
