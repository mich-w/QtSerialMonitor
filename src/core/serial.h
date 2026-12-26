#ifndef SERIAL_H
#define SERIAL_H

#include "transport.h"

#include <QObject>
#include <QSerialPort>
#include <QSerialPortInfo>
#include <QTimer>

enum SERIAL_READ_MODE
{
    canReadLine_ReadLine = 0,
    canReadLine_ReadAll,
    bytesAvailable_ReadLine,
    bytesAvailable_ReadAll
};

class Serial : public Transport
{
    Q_OBJECT
public:
    explicit Serial(QObject *parent = nullptr);
    ~Serial();
    bool begin(QString parsedPortName, qint32 parsedBaudRate, QString dataBits, QString parity, QString stopBits, QString flowControl, bool dtrOn);
    bool end();
    bool isOpen() override;
    bool send(const QByteArray &message);
    bool send(QString message);
    bool setReadMode(int mode);
    QString getSerialInfo();
    QList<int> getAvailibleBaudRates();
public slots:
    void readString();

private slots:
    void readUnfinishedLine();
    void handleError(QSerialPort::SerialPortError error);

private:
    QSerialPort *serialDevice = nullptr;
    SERIAL_READ_MODE stringReadMode = canReadLine_ReadLine;

    // The canReadLine modes wait for a line end. Data without one (prompts, binary) is passed on
    // when the port has been quiet for a moment or a lot of it has piled up.
    static constexpr int UnfinishedLineTimeoutMs = 100;
    static constexpr qint64 MaxUnfinishedLineBytes = 4096;
    QTimer unfinishedLineTimer;
};

#endif // SERIAL_H
