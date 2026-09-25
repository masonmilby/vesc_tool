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

static QByteArray beU32(quint32 v)
{
    QByteArray b;
    b.append(char((v >> 24) & 0xFF));
    b.append(char((v >> 16) & 0xFF));
    b.append(char((v >> 8) & 0xFF));
    b.append(char(v & 0xFF));
    return b;
}

static QByteArray beU16(quint16 v)
{
    QByteArray b;
    b.append(char((v >> 8) & 0xFF));
    b.append(char(v & 0xFF));
    return b;
}

// Two idle ids ("pitch", "agr.q") and one runtime id ("setpoint").
static QByteArray idsMessage()
{
    QByteArray msg;
    msg.append(char(101));
    msg.append(char(32));
    msg.append(char(2));
    msg.append(pstr("pitch"));
    msg.append(pstr("agr.q"));
    msg.append(char(1));
    msg.append(pstr("setpoint"));
    return msg;
}

// mask 0x05 = running + alert trailer. State flags encode mode 0, state 3, wheelslip 1.
static QByteArray sampleMessage(quint8 mask)
{
    const quint32 stateFlags = (0u << 28) | (3u << 24) | (1u << 22) | (1u << 16) | (2u << 12);

    QByteArray msg;
    msg.append(char(101));
    msg.append(char(31));
    msg.append(char(mask));
    msg.append(char(0x01));            // extra flags: recording
    msg.append(beU32(184277));         // time.now, in ticks
    msg.append(beU32(stateFlags));
    msg.append(beU16(0xC000));         // pitch      = -2.0
    msg.append(beU16(0x3C00));         // agr.q  =  1.0
    if (mask & 0x01) {
        msg.append(beU16(0x3555));     // setpoint   =  0.333251953125
    }
    if (mask & 0x02) {
        msg.append(beU16(0x0000));
        msg.append(beU16(0x0000));
    }
    if (mask & 0x04) {
        msg.append(beU32(0x0000000A)); // alert mask
        msg.append(beU32(0));          // reserved
        msg.append(char(7));           // fw fault code
    }
    return msg;
}

static QJsonObject decodedObject(const QByteArray &line)
{
    return QJsonDocument::fromJson(line.trimmed()).object();
}

static QByteArray fixedStr(const char *s, int width)
{
    QByteArray b(s);
    b.truncate(width);
    while (b.size() < width) {
        b.append('\0');
    }
    return b;
}

static QByteArray infoMessage()
{
    QByteArray msg;
    msg.append(char(101));
    msg.append(char(0));
    msg.append(char(2));                   // info version
    msg.append(char(0));                   // flags
    msg.append(fixedStr("Refloat", 20));
    msg.append(char(1));                   // major
    msg.append(char(2));                   // minor
    msg.append(char(3));                   // patch
    msg.append(fixedStr("agr", 20));
    msg.append(beU32(0x0B43EFEA));         // git hash
    msg.append(beU32(832));                // SYSTEM_TICK_RATE_HZ
    msg.append(beU32(0x80000000));         // capabilities: recorder available
    return msg;
}

// Captured from a live board over BLE: Refloat 1.3.0-beta2, git 7e49d0da, 2026-09-24.
// Each string is a full custom-app-data message, [packageId=101][cmd]... included, exactly
// what handleAppData() expects. Refresh with VESC_STATS_DUMP_RAW=1 against real hardware if
// Refloat's rt_data.h or the frame trailer ever changes.
static const char *kGoldenInfo58 =
    "650002005265666c6f61740000000000000000000000000001030062657461320000000000000000000000000000007e"
    "49d0da000027100000000100";

static const char *kGoldenIds464 =
    "6520190a636f6e74726f6c2e64740c636f6e74726f6c2e66726571057370656564046572706d0763757272656e740b64"
    "69725f63757272656e740c66696c745f63757272656e740a647574795f6379636c650c626174745f766f6c746167650c"
    "626174745f63757272656e740b6d6f736665745f74656d700a6d6f746f725f74656d700570697463680d62616c616e63"
    "655f706974636804726f6c6c086164635f6c656674096164635f72696768740c72656d6f74652e696e70757405616772"
    "2e71096167722e6772616465096167722e67617465730e6167722e636c6561725f6e6f73650e6167722e636c6561725f"
    "7461696c0d6167722e73756d5f72657369640c6167722e6e6f64655f6372630c08736574706f696e740c6174722e7365"
    "74706f696e74136272616b655f74696c742e736574706f696e7414746f727175655f74696c742e736574706f696e7412"
    "7475726e5f74696c742e736574706f696e740f72656d6f74652e736574706f696e740f62616c616e63655f6375727265"
    "6e740e6174722e616363656c5f646966660f6174722e73706565645f626f6f7374146174722e7472616e736974696f6e"
    "5f626f6f73740e626f6f737465722e746f727175650c6167722e736574706f696e74";

static const char *kGoldenSampleIdle69 =
    "651f0400000dfda0020000103d076284000000000000000000001109573f00004eb14dce4d414d4239b3169a129a0000"
    "7fff000050607fff7fff7fff50c0000000000000000000";

static const char *kGoldenSampleRunning93 =
    "651f050000301ccf03c000103d5262870000000040de40de40591d17573f15dc4ef14d9fb004a59bba4c4279427b0000"
    "ae7fb08153e02ef8303bb15650c000000000000080000000000040eb000000003c0000000000000000000000000000";

static QByteArray goldenBytes(const char *hex)
{
    return QByteArray::fromHex(QByteArray(hex));
}

class TstPackageRtDecoder : public QObject
{
    Q_OBJECT

private slots:
    void float16_knownValues();
    void float16_subnormalAndLimits();
    void ids_populateFieldLists();
    void ids_ignoreForeignPackage();
    void sample_decodesValuesAndState();
    void sample_omitsRuntimeKeysWhenNotRunning();
    void sample_shortFrameIsAnError();
    void sample_longFrameIgnoresTrailingBytes();
    void sample_beforeIdsYieldsNothing();
    void header_emittedWhenInfoAndIdsBothPresent();
    void header_notEmittedUntilBothArrive();
    void header_truncatedInfoIsAnError();
    void wireBytes_requestCommands();
    void wireBytes_eventLine();
    void goldenVectors_headerFromLiveBoard();
    void goldenVectors_idleSampleFromLiveBoard();
    void goldenVectors_runningSampleFromLiveBoard();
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
    msg.append(pstr("agr.q"));
    msg.append(char(1));
    msg.append(pstr("setpoint"));

    PackageRtDecoder dec;
    PackageRtDecoder::Result r = dec.handleAppData(msg, 1785312345678LL);

    // Ids alone are not enough for a header; package info has not arrived.
    QCOMPARE(r.kind, PackageRtDecoder::NoResult);
    QCOMPARE(dec.isReady(), false);
    QCOMPARE(dec.idleIds(), QStringList() << "pitch" << "agr.q");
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

void TstPackageRtDecoder::sample_decodesValuesAndState()
{
    PackageRtDecoder dec;
    dec.handleAppData(idsMessage(), 1LL);

    PackageRtDecoder::Result r = dec.handleAppData(sampleMessage(0x05), 1785312345678LL);
    QCOMPARE(r.kind, PackageRtDecoder::SampleLine);
    QVERIFY(r.line.endsWith('\n'));

    const QJsonObject o = decodedObject(r.line);
    QCOMPARE(o["type"].toString(), QString("sample"));
    QCOMPARE(qint64(o["t"].toDouble()), 1785312345678LL);
    QCOMPARE(qint64(o["pkg_ticks"].toDouble()), 184277LL);

    QCOMPARE(float(o["pitch"].toDouble()), -2.0f);
    QCOMPARE(float(o["agr.q"].toDouble()), 1.0f);
    QCOMPARE(float(o["setpoint"].toDouble()), 0.333251953125f);

    QCOMPARE(o["state"].toInt(), 3);
    QCOMPARE(o["mode"].toInt(), 0);
    QCOMPARE(o["footpad"].toInt(), 1);
    QCOMPARE(o["sat"].toInt(), 2);
    QCOMPARE(o["wheelslip"].toBool(), true);
    QCOMPARE(o["charging"].toBool(), false);
    QCOMPARE(o["recording"].toBool(), true);
    QCOMPARE(o["alerts"].toInt(), 10);
    QCOMPARE(o["fw_fault"].toInt(), 7);
}

void TstPackageRtDecoder::sample_omitsRuntimeKeysWhenNotRunning()
{
    PackageRtDecoder dec;
    dec.handleAppData(idsMessage(), 1LL);

    // mask 0x04: alert trailer only, not running.
    PackageRtDecoder::Result r = dec.handleAppData(sampleMessage(0x04), 2LL);
    QCOMPARE(r.kind, PackageRtDecoder::SampleLine);

    const QJsonObject o = decodedObject(r.line);
    QVERIFY(o.contains("pitch"));
    QVERIFY(!o.contains("setpoint"));
}

void TstPackageRtDecoder::sample_shortFrameIsAnError()
{
    PackageRtDecoder dec;
    dec.handleAppData(idsMessage(), 1LL);

    QByteArray msg = sampleMessage(0x05);
    msg.chop(4);

    PackageRtDecoder::Result r = dec.handleAppData(msg, 3LL);
    QCOMPARE(r.kind, PackageRtDecoder::ErrorLine);

    const QJsonObject o = decodedObject(r.line);
    QCOMPARE(o["error"].toString(), QString("frame layout mismatch"));
    QCOMPARE(o["expected"].toInt(), 25);
    QCOMPARE(o["actual"].toInt(), 21);

    // Samples stay suppressed until a fresh id list arrives.
    QCOMPARE(dec.isSuppressed(), true);
    PackageRtDecoder::Result again = dec.handleAppData(sampleMessage(0x05), 4LL);
    QCOMPARE(again.kind, PackageRtDecoder::NoResult);
}

void TstPackageRtDecoder::sample_longFrameIgnoresTrailingBytes()
{
    PackageRtDecoder dec;
    dec.handleAppData(idsMessage(), 1LL);

    QByteArray msg = sampleMessage(0x05);
    msg.append(beU32(0xDEADBEEF));   // a future Refloat appends to the trailer

    PackageRtDecoder::Result r = dec.handleAppData(msg, 5LL);
    QCOMPARE(r.kind, PackageRtDecoder::SampleLine);
    QCOMPARE(float(decodedObject(r.line)["setpoint"].toDouble()), 0.333251953125f);
}

void TstPackageRtDecoder::sample_beforeIdsYieldsNothing()
{
    PackageRtDecoder dec;
    PackageRtDecoder::Result r = dec.handleAppData(sampleMessage(0x05), 6LL);
    QCOMPARE(r.kind, PackageRtDecoder::NoResult);
}

void TstPackageRtDecoder::header_emittedWhenInfoAndIdsBothPresent()
{
    PackageRtDecoder dec;
    QCOMPARE(dec.handleAppData(idsMessage(), 1LL).kind, PackageRtDecoder::NoResult);

    PackageRtDecoder::Result r = dec.handleAppData(infoMessage(), 1785312345678LL);
    QCOMPARE(r.kind, PackageRtDecoder::HeaderLine);
    QCOMPARE(dec.isReady(), true);
    QCOMPARE(dec.lastHeaderLine(), r.line);

    const QJsonObject o = decodedObject(r.line);
    QCOMPARE(o["type"].toString(), QString("header"));
    QCOMPARE(o["schema"].toInt(), 1);
    QCOMPARE(qint64(o["t"].toDouble()), 1785312345678LL);

    const QJsonObject pkg = o["pkg"].toObject();
    QCOMPARE(pkg["name"].toString(), QString("Refloat"));
    QCOMPARE(pkg["version"].toString(), QString("1.2.3"));
    QCOMPARE(pkg["suffix"].toString(), QString("agr"));
    QCOMPARE(pkg["git"].toString(), QString("0b43efea"));
    QCOMPARE(pkg["tick_rate_hz"].toInt(), 832);
    QCOMPARE(pkg["recorder_capable"].toBool(), true);

    const QJsonArray idle = o["fields_idle"].toArray();
    QCOMPARE(idle.size(), 2);
    QCOMPARE(idle.at(1).toString(), QString("agr.q"));
    QCOMPARE(o["fields_runtime"].toArray().size(), 1);
}

void TstPackageRtDecoder::header_notEmittedUntilBothArrive()
{
    PackageRtDecoder dec;
    QCOMPARE(dec.handleAppData(infoMessage(), 1LL).kind, PackageRtDecoder::NoResult);
    QCOMPARE(dec.isReady(), false);
    QCOMPARE(dec.handleAppData(idsMessage(), 2LL).kind, PackageRtDecoder::HeaderLine);
}

void TstPackageRtDecoder::header_truncatedInfoIsAnError()
{
    QByteArray msg = infoMessage();
    msg.chop(8);

    PackageRtDecoder dec;
    PackageRtDecoder::Result r = dec.handleAppData(msg, 3LL);
    QCOMPARE(r.kind, PackageRtDecoder::ErrorLine);
    QCOMPARE(decodedObject(r.line)["error"].toString(), QString("truncated package info"));
}

// Hand-verified against Refloat's cmd_info and on_command_received: package id 101,
// COMMAND_INFO=0 (version 2, flags 0), COMMAND_REALTIME_DATA_INTERNAL_IDS=32,
// COMMAND_REALTIME_DATA_INTERNAL=31. A typo in any of these silently never starts the
// handshake, and with no hardware in the loop this is the only thing that would catch it.
void TstPackageRtDecoder::wireBytes_requestCommands()
{
    QByteArray info;
    info.append(char(101));
    info.append(char(0));
    info.append(char(2));
    info.append(char(0));
    QCOMPARE(PackageRtDecoder::requestInfo(), info);

    QByteArray ids;
    ids.append(char(101));
    ids.append(char(32));
    QCOMPARE(PackageRtDecoder::requestIds(), ids);

    QByteArray sample;
    sample.append(char(101));
    sample.append(char(31));
    QCOMPARE(PackageRtDecoder::requestSample(), sample);
}

void TstPackageRtDecoder::wireBytes_eventLine()
{
    const QByteArray line = PackageRtDecoder::eventLine("disconnected", 1785312345678LL);
    QVERIFY(line.endsWith('\n'));

    const QJsonObject o = decodedObject(line);
    QCOMPARE(o["type"].toString(), QString("event"));
    QCOMPARE(qint64(o["t"].toDouble()), 1785312345678LL);
    QCOMPARE(o["event"].toString(), QString("disconnected"));
}

// The 25/12 id counts and every id name below were hand-verified against the live board's
// raw hex independently of this decoder.
void TstPackageRtDecoder::goldenVectors_headerFromLiveBoard()
{
    PackageRtDecoder dec;
    QCOMPARE(dec.handleAppData(goldenBytes(kGoldenIds464), 1LL).kind, PackageRtDecoder::NoResult);

    PackageRtDecoder::Result r = dec.handleAppData(goldenBytes(kGoldenInfo58), 1785312345678LL);
    QCOMPARE(r.kind, PackageRtDecoder::HeaderLine);

    QCOMPARE(dec.idleIds().size(), 25);
    QCOMPARE(dec.runtimeIds().size(), 12);

    static const char *idleIdsExpected[] = {
        "agr.q", "agr.grade", "agr.gates", "agr.clear_nose", "agr.clear_tail", "agr.sum_resid",
        "agr.node_crc", "pitch", "balance_pitch", "roll", "erpm", "speed", "duty_cycle",
        "batt_voltage"
    };
    for (size_t i = 0; i < sizeof(idleIdsExpected) / sizeof(idleIdsExpected[0]); i++) {
        QVERIFY2(dec.idleIds().contains(QString(idleIdsExpected[i])), idleIdsExpected[i]);
    }

    static const char *runtimeIdsExpected[] = {
        "setpoint", "atr.setpoint", "agr.setpoint", "balance_current"
    };
    for (size_t i = 0; i < sizeof(runtimeIdsExpected) / sizeof(runtimeIdsExpected[0]); i++) {
        QVERIFY2(dec.runtimeIds().contains(QString(runtimeIdsExpected[i])), runtimeIdsExpected[i]);
    }

    const QJsonObject o = decodedObject(r.line);
    QCOMPARE(o["type"].toString(), QString("header"));

    const QJsonObject pkg = o["pkg"].toObject();
    QCOMPARE(pkg["name"].toString(), QString("Refloat"));
    QCOMPARE(pkg["version"].toString(), QString("1.3.0"));
    QCOMPARE(pkg["suffix"].toString(), QString("beta2"));
    QCOMPARE(pkg["git"].toString(), QString("7e49d0da"));
    QCOMPARE(pkg["tick_rate_hz"].toInt(), 10000);
    QCOMPARE(pkg["recorder_capable"].toBool(), false);

    QCOMPARE(o["fields_idle"].toArray().size(), 25);
    QCOMPARE(o["fields_runtime"].toArray().size(), 12);
}

void TstPackageRtDecoder::goldenVectors_idleSampleFromLiveBoard()
{
    PackageRtDecoder dec;
    dec.handleAppData(goldenBytes(kGoldenIds464), 1LL);

    PackageRtDecoder::Result r = dec.handleAppData(goldenBytes(kGoldenSampleIdle69), 2LL);
    QCOMPARE(r.kind, PackageRtDecoder::SampleLine);

    const QJsonObject o = decodedObject(r.line);
    QCOMPARE(o["type"].toString(), QString("sample"));
    QCOMPARE(qint64(o["pkg_ticks"].toDouble()), 916896LL);
    QCOMPARE(o["state"].toInt(), 2);

    // A spread of idle values, hand-decoded from the raw hex: enough that a field dropped,
    // duplicated, or shifted by one in the idle-id walk would land on the wrong float16.
    QCOMPARE(float(o["pitch"].toDouble()), 21.015625f);
    QCOMPARE(float(o["batt_voltage"].toDouble()), 115.9375f);
    QCOMPARE(float(o["control.freq"].toDouble()), 834.0f);
    QCOMPARE(float(o["agr.gates"].toDouble()), 35.0f);
    QCOMPARE(float(o["agr.node_crc"].toDouble()), 38.0f);   // last idle id: catches a fencepost
    // Board on its tail, no sane range yet: the chord rides the wire as a half-float NaN and
    // reaches the line as null, which the align tooling reads as missing.
    QVERIFY(o.contains("agr.q"));
    QVERIFY(o["agr.q"].isNull());

    QCOMPARE(o["alerts"].toInt(), 0);
    QCOMPARE(o["fw_fault"].toInt(), 0);

    QVERIFY(!o.contains("setpoint"));
    QVERIFY(!o.contains("agr.setpoint"));
    QVERIFY(!o.contains("balance_current"));
}

void TstPackageRtDecoder::goldenVectors_runningSampleFromLiveBoard()
{
    PackageRtDecoder dec;
    dec.handleAppData(goldenBytes(kGoldenIds464), 1LL);

    PackageRtDecoder::Result r = dec.handleAppData(goldenBytes(kGoldenSampleRunning93), 3LL);
    QCOMPARE(r.kind, PackageRtDecoder::SampleLine);

    const QJsonObject o = decodedObject(r.line);
    QCOMPARE(qint64(o["pkg_ticks"].toDouble()), 3153103LL);

    QCOMPARE(o["mode"].toInt(), 0);
    QCOMPARE(o["state"].toInt(), 3);
    QCOMPARE(o["footpad"].toInt(), 3);
    QCOMPARE(o["state_flags"].toString(), QString("0x03c00010"));

    QCOMPARE(float(o["pitch"].toDouble()), -0.12548828125f);
    QCOMPARE(float(o["batt_voltage"].toDouble()), 115.9375f);
    QCOMPARE(float(o["agr.gates"].toDouble()), 63.0f);   // differs from the idle sample's 35.0
    QCOMPARE(float(o["agr.q"].toDouble()), -0.10150146484375f);

    QVERIFY(o.contains("setpoint"));
    QCOMPARE(float(o["setpoint"].toDouble()), 0.0f);
    QCOMPARE(float(o["balance_current"].toDouble()), 2.458984375f);
    QCOMPARE(float(o["atr.transition_boost"].toDouble()), 1.0f);
    QVERIFY(o.contains("agr.setpoint"));
    QCOMPARE(float(o["booster.torque"].toDouble()), 0.0f);   // last runtime id: fencepost

    QCOMPARE(o["alerts"].toInt(), 0);
    QCOMPARE(o["fw_fault"].toInt(), 0);
}

QTEST_APPLESS_MAIN(TstPackageRtDecoder)
#include "tst_packagertdecoder.moc"
