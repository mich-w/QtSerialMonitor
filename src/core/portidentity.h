#ifndef PORTIDENTITY_H
#define PORTIDENTITY_H

#include <QList>
#include <QMetaType>
#include <QSerialPortInfo>
#include <QString>
#include <QStringList>

// What we remember about a serial device to find it again after it was unplugged.
struct PortIdentity
{
    QString portName;
    QString serialNumber;
    QString description;
    quint16 vendorId = 0;
    quint16 productId = 0;
    bool hasUsbIds = false;

    static PortIdentity fromInfo(const QSerialPortInfo &info);
    static QList<PortIdentity> available();

    // Name of the port in `candidates` that is most likely the same device, or empty.
    // Preference: same USB serial number > same VID:PID (+description) > same port name.
    // otherPorts: names of ports that belong to other devices (they were there while `wanted` was connected).
    static QString findMatch(const PortIdentity &wanted, const QList<PortIdentity> &candidates, const QStringList &otherPorts = {});

    // The names that are still in use. A name that disappeared may come back as a different device.
    static QStringList stillPresent(const QStringList &names, const QList<PortIdentity> &ports);
};

Q_DECLARE_METATYPE(PortIdentity)

#endif // PORTIDENTITY_H
