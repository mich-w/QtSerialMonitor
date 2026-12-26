#ifndef NUMBERFORMAT_H
#define NUMBERFORMAT_H

#include <QLocale>
#include <QString>

// Shortest text that reads back as exactly the same number - for files (the default is only 6 digits).
inline QString exactNumber(double value)
{
    return QString::number(value, 'g', QLocale::FloatingPointShortest);
}

#endif // NUMBERFORMAT_H
