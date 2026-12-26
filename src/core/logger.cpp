#include "logger.h"
#include "numberformat.h"

#include <QSet>

namespace
{
    const char *const timeColumnLabel = "time";

    QString quoted(const QString &text) { return "\"" + QString(text).replace("\"", "\"\"") + "\""; }
}

Logger::Logger(QObject *parent) : QObject(parent)
{
}

Logger::~Logger()
{
    closeFile();
}

QString Logger::timeStamp(long msOfDay)
{
    if (msOfDay < 0)
        return QDateTime::currentDateTimeUtc().toString("yyyy-MM-ddTHH:mm:ss.zzzZ");
    return QDateTime(QDate::currentDate(), QTime::fromMSecsSinceStartOfDay(int(msOfDay))).toUTC().toString("yyyy-MM-ddTHH:mm:ss.zzzZ");
}

QList<QPair<int, int>> Logger::records(const QStringList &labels)
{
    QList<QPair<int, int>> result;
    QSet<QString> seen;
    int begin = 0;
    for (auto i = 0; i < labels.count(); ++i)
    {
        if (seen.contains(labels[i]))
        {
            result.append({begin, i});
            begin = i;
            seen.clear();
        }
        seen.insert(labels[i]);
    }
    if (begin < labels.count())
        result.append({begin, int(labels.count())});
    return result;
}

bool Logger::openFile(QString fileName, bool trunc)
{
    closeFile();

    if (fileName.isEmpty())
        return false;

    logFile = new QFile(fileName);
    if (!logFile->open(QFile::ReadWrite))
    {
        qWarning() << "Unable to open log file" << fileName << logFile->errorString();
        delete logFile;
        logFile = nullptr;
        return false;
    }

    if (trunc)
        logFile->resize(0);

    return true;
}

void Logger::closeFile()
{
    if (logFile != nullptr)
    {
        logFile->close();
        delete logFile;
        logFile = nullptr;
    }

    clearWriteBuffer();
}

bool Logger::beginLog(QString path, bool autoLogging, QString fileName, bool truncateFile)
{
    if (logFile != nullptr)
        return true; // already logging

    if (!QDir().mkpath(path))
    {
        qWarning() << "Invalid log directory" << path;
        return false;
    }

    QString fullPath;
    if (autoLogging)
    {
        const int dot = fileName.lastIndexOf('.');
        const QString extension = dot >= 0 ? fileName.mid(dot) : QString(".txt");
        fullPath = path + "/" + QDateTime::currentDateTime().toString("yyyy-MM-dd_hh.mm.ss.zzz_") + "Log" + extension;
    }
    else
    {
        fullPath = path + "/" + fileName;
    }

    if (!openFile(fullPath, truncateFile))
        return false;

    // Appending to an existing CSV - reuse its header so columns stay aligned.
    if (fullPath.endsWith(".csv", Qt::CaseInsensitive) && logFile->size() > 0)
    {
        logFile->seek(0);
        const QString header = QString::fromUtf8(logFile->readLine()).trimmed();
        for (QString label : header.split(',', Qt::SkipEmptyParts))
        {
            label = label.trimmed();
            if (label.startsWith('"') && label.endsWith('"') && label.length() >= 2)
                label = label.mid(1, label.length() - 2).replace("\"\"", "\"");
            csvLabelsBuffer.append(label);
        }
    }

    logFile->seek(logFile->size()); // append, never overwrite existing content
    return true;
}

bool Logger::isOpen()
{
    return logFile != nullptr;
}

void Logger::writeLine(const QString &line)
{
    if (logFile == nullptr)
        return;

    logFile->seek(logFile->size());
    logFile->write((line + "\n").toUtf8());
    logFile->flush();
}

void Logger::writeLogTXTLine(QString lineToAppend, bool simplifyText, const QList<long> &timesMsOfDay)
{
    // Split before simplifying: simplified() turns line breaks into spaces.
    static const QRegularExpression lineBreaks("[\\r\\n]+");
    const QStringList lines = lineToAppend.split(lineBreaks, Qt::SkipEmptyParts);
    const bool haveTimes = timesMsOfDay.count() == lines.count();
    for (auto i = 0; i < lines.count(); ++i)
    {
        const QString line = simplifyText ? lines[i].simplified() : lines[i];
        if (!line.isEmpty())
            writeLine(timeStamp(haveTimes ? timesMsOfDay[i] : -1) + " " + line);
    }
}

void Logger::writeLogTXTParsedData(QStringList labelList, QList<double> dataList, const QList<long> &timesMsOfDay)
{
    const auto count = qMin(labelList.count(), dataList.count());
    labelList = labelList.mid(0, count);

    for (const auto &record : records(labelList)) // one log line per received line
    {
        QStringList parts;
        for (auto i = record.first; i < record.second; ++i)
            parts.append(labelList[i] + " " + exactNumber(dataList[i]));
        const long time = record.first < timesMsOfDay.count() ? timesMsOfDay[record.first] : -1;
        writeLine(timeStamp(time) + " " + parts.join(" :: "));
    }
}

QString Logger::csvColumnName(const QString &label)
{
    return label == timeColumnLabel ? label + " (device)" : label;
}

void Logger::rewriteCSVHeader()
{
    QStringList header;
    for (const auto &label : csvLabelsBuffer)
        header.append(quoted(label));

    logFile->seek(0);
    QByteArray content = logFile->readAll();

    // Drop the old header (first line), if the file has one.
    if (content.startsWith('"'))
    {
        const int newLine = content.indexOf('\n');
        content = newLine >= 0 ? content.mid(newLine + 1) : QByteArray();
    }

    logFile->resize(0);
    logFile->seek(0);
    logFile->write((header.join(',') + "\n").toUtf8());
    logFile->write(content);
    logFile->flush();
}

void Logger::writeLogCSV(QStringList labelList, QList<double> dataList, const QList<long> &timesMsOfDay, bool addTime)
{
    const auto count = qMin(labelList.count(), dataList.count());
    if (logFile == nullptr || count == 0)
        return;
    labelList = labelList.mid(0, count);
    if (addTime)
        for (auto &label : labelList)
            label = csvColumnName(label);

    bool headerChanged = false;

    if (addTime && !csvLabelsBuffer.contains(timeColumnLabel))
    {
        csvLabelsBuffer.insert(0, timeColumnLabel);
        headerChanged = true;
    }

    for (const auto &label : labelList)
    {
        if (!csvLabelsBuffer.contains(label))
        {
            csvLabelsBuffer.append(label);
            headerChanged = true;
        }
    }

    if (headerChanged)
        rewriteCSVHeader();

    // One row per record; missing values are left empty so columns stay aligned.
    for (const auto &record : records(labelList))
    {
        const QStringList recordLabels = labelList.mid(record.first, record.second - record.first);
        const long time = record.first < timesMsOfDay.count() ? timesMsOfDay[record.first] : -1;

        QStringList row;
        for (const auto &column : csvLabelsBuffer)
        {
            const int index = recordLabels.indexOf(column);
            if (index >= 0)
                row.append(exactNumber(dataList[record.first + index]));
            else if (column == timeColumnLabel && addTime)
                row.append(timeStamp(time));
            else
                row.append(QString());
        }
        writeLine(row.join(','));
    }
}

void Logger::clearWriteBuffer()
{
    csvLabelsBuffer.clear();
}
