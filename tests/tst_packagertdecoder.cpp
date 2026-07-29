#include <QtTest>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>

#include "packagertdecoder.h"

// Refloat sends [len][chars] with no terminating NUL.
static QByteArray pstr(const char *s)
{
    QByteArray b(s);
    QByteArray out;
    out.append(char(b.size()));
    out.append(b);
    return out;
}

class TstPackageRtDecoder : public QObject
{
    Q_OBJECT

private slots:
    void float16_knownValues();
    void float16_subnormalAndLimits();
    void ids_populateFieldLists();
    void ids_ignoreForeignPackage();
};

void TstPackageRtDecoder::float16_knownValues()
{
    QCOMPARE(PackageRtDecoder::float16ToFloat(0x0000), 0.0f);
    QCOMPARE(PackageRtDecoder::float16ToFloat(0x3C00), 1.0f);
    QCOMPARE(PackageRtDecoder::float16ToFloat(0xC000), -2.0f);
    QCOMPARE(PackageRtDecoder::float16ToFloat(0x3555), 0.333251953125f);
}

void TstPackageRtDecoder::float16_subnormalAndLimits()
{
    // Smallest subnormal: 2^-24. Smallest normal: 2^-14. Largest finite: 65504.
    QCOMPARE(PackageRtDecoder::float16ToFloat(0x0001), 5.9604644775390625e-08f);
    QCOMPARE(PackageRtDecoder::float16ToFloat(0x0400), 6.103515625e-05f);
    QCOMPARE(PackageRtDecoder::float16ToFloat(0x7BFF), 65504.0f);
    QCOMPARE(PackageRtDecoder::float16ToFloat(0xFBFF), -65504.0f);
}

void TstPackageRtDecoder::ids_populateFieldLists()
{
    QByteArray msg;
    msg.append(char(101));
    msg.append(char(32));
    msg.append(char(2));
    msg.append(pstr("pitch"));
    msg.append(pstr("agr.g_cmd"));
    msg.append(char(1));
    msg.append(pstr("setpoint"));

    PackageRtDecoder dec;
    PackageRtDecoder::Result r = dec.handleAppData(msg, 1785312345678LL);

    // Ids alone are not enough for a header; package info has not arrived.
    QCOMPARE(r.kind, PackageRtDecoder::NoResult);
    QCOMPARE(dec.isReady(), false);
    QCOMPARE(dec.idleIds(), QStringList() << "pitch" << "agr.g_cmd");
    QCOMPARE(dec.runtimeIds(), QStringList() << "setpoint");
}

void TstPackageRtDecoder::ids_ignoreForeignPackage()
{
    QByteArray msg;
    msg.append(char(42));   // not Refloat
    msg.append(char(32));
    msg.append(char(1));
    msg.append(pstr("pitch"));

    PackageRtDecoder dec;
    PackageRtDecoder::Result r = dec.handleAppData(msg, 1LL);

    QCOMPARE(r.kind, PackageRtDecoder::NoResult);
    QCOMPARE(dec.idleIds().size(), 0);
}

QTEST_APPLESS_MAIN(TstPackageRtDecoder)
#include "tst_packagertdecoder.moc"
