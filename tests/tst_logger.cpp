#include "logger.h"
#include "localtime.h"

#include <QTemporaryDir>
#include <QtTest>

class TestLogger : public QObject
{
    Q_OBJECT

    static QStringList readLines(const QString &path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return {};
        return QString::fromUtf8(file.readAll()).split('\n', Qt::SkipEmptyParts);
    }

private slots:
    void initTestCase() { useNonUtcTimeZone(); }

    void csvColumnsStayAligned()
    {
        QTemporaryDir dir;
        {
            Logger logger;
            QVERIFY(logger.beginLog(dir.path(), false, "x.csv", true));
            logger.writeLogCSV({"a"}, {1});
            logger.writeLogCSV({"a", "b"}, {2, 3});
            logger.writeLogCSV({"b"}, {4});
        }

        const auto lines = readLines(dir.filePath("x.csv"));
        QCOMPARE(lines.count(), 4);
        QCOMPARE(lines[0], QString("\"time\",\"a\",\"b\""));
        QVERIFY(lines[1].endsWith(",1"));
        QVERIFY(lines[2].endsWith(",2,3"));
        QVERIFY(lines[3].endsWith(",,4"));
    }

    void csvOneRowPerRecord() // values of lines that arrived together used to collapse into one row
    {
        QTemporaryDir dir;
        {
            Logger logger;
            QVERIFY(logger.beginLog(dir.path(), false, "x.csv", true));
            const long t1 = QTime(10, 0, 0, 100).msecsSinceStartOfDay(), t2 = QTime(10, 0, 0, 200).msecsSinceStartOfDay();
            logger.writeLogCSV({"a", "b", "a", "b"}, {1, 2, 3, 4}, {t1, t1, t2, t2});
        }

        const auto lines = readLines(dir.filePath("x.csv"));
        QCOMPARE(lines.count(), 3);
        QVERIFY(lines[1].endsWith(",1,2"));
        QVERIFY(lines[2].endsWith(",3,4"));
        // Time column = arrival time of each line.
        QCOMPARE(QDateTime::fromString(lines[1].section(',', 0, 0), Qt::ISODateWithMs).toLocalTime().time(), QTime(10, 0, 0, 100));
        QCOMPARE(QDateTime::fromString(lines[2].section(',', 0, 0), Qt::ISODateWithMs).toLocalTime().time(), QTime(10, 0, 0, 200));
    }

    void txtParsedDataOneLinePerRecord()
    {
        QTemporaryDir dir;
        {
            Logger logger;
            QVERIFY(logger.beginLog(dir.path(), false, "x.txt", true));
            logger.writeLogTXTParsedData({"a", "b", "a", "b"}, {1, 2, 3, 4});
        }
        const auto lines = readLines(dir.filePath("x.txt"));
        QCOMPARE(lines.count(), 2);
        QVERIFY(lines[0].endsWith(" a 1 :: b 2"));
        QVERIFY(lines[1].endsWith(" a 3 :: b 4"));
    }

    void csvAppendReusesHeader()
    {
        QTemporaryDir dir;
        {
            Logger logger;
            QVERIFY(logger.beginLog(dir.path(), false, "x.csv", true));
            logger.writeLogCSV({"a", "b"}, {1, 2});
        }
        {
            Logger logger;
            QVERIFY(logger.beginLog(dir.path(), false, "x.csv", false));
            logger.writeLogCSV({"c", "a"}, {5, 6});
        }

        const auto lines = readLines(dir.filePath("x.csv"));
        QCOMPARE(lines.count(), 3);
        QCOMPARE(lines[0], QString("\"time\",\"a\",\"b\",\"c\""));
        QVERIFY(lines[1].endsWith(",1,2"));
        QVERIFY(lines[2].endsWith(",6,,5"));
    }

    void txtAppendsWithIsoTimestamps()
    {
        QTemporaryDir dir;
        {
            Logger logger;
            QVERIFY(logger.beginLog(dir.path(), false, "x.txt", false));
            logger.writeLogTXTLine("hello\r\nworld", false);
            logger.writeLogTXTParsedData({"a", "b"}, {1.5, 2});
        }
        {
            Logger logger;
            QVERIFY(logger.beginLog(dir.path(), false, "x.txt", false));
            logger.writeLogTXTLine("appended", false);
        }

        const auto lines = readLines(dir.filePath("x.txt"));
        QCOMPARE(lines.count(), 4);
        QVERIFY(lines[0].endsWith(" hello"));
        QVERIFY(lines[1].endsWith(" world"));
        QVERIFY(lines[2].endsWith(" a 1.5 :: b 2"));
        QVERIFY(lines[3].endsWith(" appended"));

        // Timestamp must parse as ISO 8601 with milliseconds (minutes, not month).
        const QString stamp = lines[0].section(' ', 0, 0);
        QVERIFY2(QDateTime::fromString(stamp, Qt::ISODateWithMs).isValid(), qPrintable(stamp));
    }

    void rawLinesOfOneBatchStaySeparate() // "Simplify whitespace" used to join them into one line
    {
        QTemporaryDir dir;
        {
            Logger logger;
            QVERIFY(logger.beginLog(dir.path(), false, "x.txt", true));
            const QList<long> times = {QTime(10, 0, 0, 100).msecsSinceStartOfDay(), QTime(10, 0, 0, 200).msecsSinceStartOfDay()};
            logger.writeLogTXTLine("temp   1\r\n temp 2\n", true, times);
        }
        const auto lines = readLines(dir.filePath("x.txt"));
        QCOMPARE(lines.count(), 2);
        QVERIFY(lines[0].endsWith("Z temp 1"));
        QVERIFY(lines[1].endsWith("Z temp 2"));
        // Each line has the time it arrived.
        QCOMPARE(QDateTime::fromString(lines[0].section(' ', 0, 0), Qt::ISODateWithMs).toLocalTime().time(), QTime(10, 0, 0, 100));
        QCOMPARE(QDateTime::fromString(lines[1].section(' ', 0, 0), Qt::ISODateWithMs).toLocalTime().time(), QTime(10, 0, 0, 200));
    }

    void deviceValueCalledTime() // used to replace the time stamp of the row
    {
        QTemporaryDir dir;
        {
            Logger logger;
            QVERIFY(logger.beginLog(dir.path(), false, "x.csv", true));
            logger.writeLogCSV({"time", "temp"}, {12345, 5});
        }
        const auto lines = readLines(dir.filePath("x.csv"));
        QCOMPARE(lines.count(), 2);
        QCOMPARE(lines[0], QString("\"time\",\"time (device)\",\"temp\""));
        QVERIFY(QDateTime::fromString(lines[1].section(',', 0, 0), Qt::ISODateWithMs).isValid());
        QVERIFY(lines[1].endsWith(",12345,5"));
    }

    void numbersKeepAllDigits()
    {
        QTemporaryDir dir;
        {
            Logger logger;
            QVERIFY(logger.beginLog(dir.path(), false, "x.csv", true));
            logger.writeLogCSV({"a", "b"}, {1700000000123.0, 101325.25});
        }
        QVERIFY(readLines(dir.filePath("x.csv"))[1].endsWith(",1700000000123,101325.25"));
    }

    void createsMissingDirectory()
    {
        QTemporaryDir dir;
        Logger logger;
        QVERIFY(logger.beginLog(dir.filePath("nested/logs"), false, "x.txt"));
        QVERIFY(QFile::exists(dir.filePath("nested/logs/x.txt")));
    }

    void autoLoggingUsesTimestampedName()
    {
        QTemporaryDir dir;
        Logger logger;
        QVERIFY(logger.beginLog(dir.path(), true, "%DateTime%_Log.csv"));
        const auto files = QDir(dir.path()).entryList(QDir::Files);
        QCOMPARE(files.count(), 1);
        QVERIFY(files[0].endsWith("_Log.csv"));
        QVERIFY(!files[0].contains(':'));
    }
};

QTEST_GUILESS_MAIN(TestLogger)
#include "tst_logger.moc"
