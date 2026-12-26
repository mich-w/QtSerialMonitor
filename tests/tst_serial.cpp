#include "serial.h"

#include <QSignalSpy>
#include <QtTest>

#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>
#endif

// Talks to the real QSerialPort through a pseudo terminal (Linux only).
class TestSerial : public QObject
{
    Q_OBJECT

#ifdef Q_OS_LINUX
    int master = -1;
    Serial *serial = nullptr;
    QByteArray received;

    void deviceSends(const QByteArray &bytes) { QCOMPARE(write(master, bytes.constData(), size_t(bytes.size())), ssize_t(bytes.size())); }

private slots:
    void init()
    {
        master = posix_openpt(O_RDWR | O_NOCTTY);
        QVERIFY(master >= 0);
        QVERIFY(grantpt(master) == 0 && unlockpt(master) == 0);
        received.clear();
        serial = new Serial;
        connect(serial, &Transport::dataReceived, this, [this](const QByteArray &bytes, bool) { received += bytes; });
        QVERIFY(serial->begin(QString::fromLocal8Bit(ptsname(master)), 115200, "Data8", "NoParity", "OneStop", "NoFlowControl", false));
    }

    void cleanup()
    {
        delete serial;
        close(master);
    }

    void promptWithoutLineEndIsShown() // the default read mode used to keep it until a newline came
    {
        deviceSends("login: ");
        QTRY_COMPARE(received, QByteArray("login: "));
    }

    void linesAreNotSplit() // text that arrives in two parts within a moment stays one chunk
    {
        QSignalSpy chunks(serial, &Transport::dataReceived);
        deviceSends("temp 2");
        QTest::qWait(20);
        QCOMPARE(chunks.count(), 0);
        deviceSends("1.5\n");
        QTRY_COMPARE(chunks.count(), 1);
        QCOMPARE(chunks[0][0].toByteArray(), QByteArray("temp 21.5\n"));
    }

    void longBinaryDataDoesNotPileUp()
    {
        QByteArray sent;
        for (int i = 0; i < 40; ++i) // never quiet for 100 ms
        {
            const QByteArray block(500, char('A' + i % 26));
            deviceSends(block);
            sent += block;
            QTest::qWait(5);
        }
        QVERIFY(received.size() > 8000);
        QTRY_COMPARE(received, sent);
    }
#else
private slots:
    void needsPseudoTerminal() { QSKIP("needs a pseudo terminal"); }
#endif
};

QTEST_GUILESS_MAIN(TestSerial)
#include "tst_serial.moc"
