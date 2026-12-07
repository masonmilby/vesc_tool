#include "packagertdecoder.h"

#include <QJsonDocument>
#include <QJsonArray>
#include <string.h>

// Stock Refloat dispatches these realtime commands outside the data_recorder_has_capability
// gate that blocks its data recorder, so /rt needs no custom Refloat build.
static const quint8 kCmdInfo = 0;
static const quint8 kCmdRealtimeData = 31;
static const quint8 kCmdRealtimeDataIds = 32;

static const char *const kErrTruncatedIds = "truncated id list";
static const char *const kErrFrameLayout = "frame layout mismatch";

// ------------------------------------------------------------------
// Decoder state
// ------------------------------------------------------------------

PackageRtDecoder::PackageRtDecoder()
{
    reset();
}

void PackageRtDecoder::reset()
{
    mHaveInfo = false;
    mHaveIds = false;
    mSuppressSamples = false;
    mPkgInfo = QJsonObject();
    mIdleIds.clear();
    mRuntimeIds.clear();
}

bool PackageRtDecoder::isReady() const
{
    return mHaveInfo && mHaveIds;
}

bool PackageRtDecoder::isSuppressed() const
{
    return mSuppressSamples;
}

QStringList PackageRtDecoder::idleIds() const
{
    return mIdleIds;
}

QStringList PackageRtDecoder::runtimeIds() const
{
    return mRuntimeIds;
}

// ------------------------------------------------------------------
// Requests
// ------------------------------------------------------------------

QByteArray PackageRtDecoder::requestInfo()
{
    QByteArray b;
    b.append(char(kPackageId));
    b.append(char(kCmdInfo));
    b.append(char(2));   // COMMAND_INFO version 2
    b.append(char(0));   // flags
    return b;
}

QByteArray PackageRtDecoder::requestIds()
{
    QByteArray b;
    b.append(char(kPackageId));
    b.append(char(kCmdRealtimeDataIds));
    return b;
}

QByteArray PackageRtDecoder::requestSample()
{
    QByteArray b;
    b.append(char(kPackageId));
    b.append(char(kCmdRealtimeData));
    return b;
}

// ------------------------------------------------------------------
// Line building
// ------------------------------------------------------------------

float PackageRtDecoder::float16ToFloat(quint16 h)
{
    const quint32 sign = quint32(h & 0x8000) << 16;
    const quint32 exp = (h >> 10) & 0x1F;
    const quint32 mant = h & 0x03FF;

    quint32 bits;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            // Subnormal half. Shift the mantissa up until its implicit bit is set, then
            // encode as a normal float with the exponent walked down to match.
            quint32 m = mant;
            quint32 shift = 0;
            while ((m & 0x0400) == 0) {
                m <<= 1;
                shift++;
            }
            m &= 0x03FF;
            bits = sign | ((113 - shift) << 23) | (m << 13);
        }
    } else if (exp == 0x1F) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 112) << 23) | (mant << 13);
    }

    float out;
    memcpy(&out, &bits, sizeof(out));
    return out;
}

QByteArray PackageRtDecoder::toLine(const QJsonObject &o)
{
    QByteArray b = QJsonDocument(o).toJson(QJsonDocument::Compact);
    b.append('\n');
    return b;
}

QByteArray PackageRtDecoder::eventLine(const QString &event, qint64 hostEpochMs,
                                       const QJsonObject &extra)
{
    QJsonObject o = extra;
    o["type"] = "event";
    o["t"] = hostEpochMs;
    o["event"] = event;
    return toLine(o);
}

QStringList PackageRtDecoder::readStringList(const QByteArray &p, int *ind, bool *ok)
{
    QStringList out;
    *ok = false;

    if (*ind >= p.size()) {
        return out;
    }

    const int count = quint8(p.at((*ind)++));
    for (int i = 0; i < count; i++) {
        if (*ind >= p.size()) {
            return out;
        }
        const int len = quint8(p.at((*ind)++));
        if (*ind + len > p.size()) {
            return out;
        }
        out.append(QString::fromLatin1(p.constData() + *ind, len));
        *ind += len;
    }

    *ok = true;
    return out;
}

// ------------------------------------------------------------------
// Replies
// ------------------------------------------------------------------

PackageRtDecoder::Result PackageRtDecoder::handleIds(const QByteArray &p, qint64 hostEpochMs)
{
    int ind = 0;
    bool ok = false;

    const QStringList idle = readStringList(p, &ind, &ok);
    if (!ok) {
        return errorResult(kErrTruncatedIds, QJsonObject(), hostEpochMs);
    }

    const QStringList runtime = readStringList(p, &ind, &ok);
    if (!ok) {
        return errorResult(kErrTruncatedIds, QJsonObject(), hostEpochMs);
    }

    mIdleIds = idle;
    mRuntimeIds = runtime;
    mHaveIds = true;
    mSuppressSamples = false;

    return maybeHeader(hostEpochMs);
}

PackageRtDecoder::Result PackageRtDecoder::handleAppData(const QByteArray &data,
                                                         qint64 hostEpochMs)
{
    Result none;

    if (data.size() < 2 || quint8(data.at(0)) != kPackageId) {
        return none;
    }

    const quint8 cmd = quint8(data.at(1));
    const QByteArray payload = data.mid(2);

    switch (cmd) {
    case kCmdInfo:
        return handleInfo(payload, hostEpochMs);
    case kCmdRealtimeDataIds:
        return handleIds(payload, hostEpochMs);
    case kCmdRealtimeData:
        return handleSample(payload, hostEpochMs);
    default:
        return none;
    }
}

PackageRtDecoder::Result PackageRtDecoder::handleInfo(const QByteArray &p, qint64 hostEpochMs)
{
    // version(1) flags(1) name(20) major(1) minor(1) patch(1) suffix(20) git(4)
    // tick rate(4) capabilities(4)
    if (p.size() < 57 || quint8(p.at(0)) != 2) {
        return errorResult("truncated package info", QJsonObject(), hostEpochMs);
    }

    QByteArray name = p.mid(2, 20);
    const int nameEnd = name.indexOf('\0');
    if (nameEnd >= 0) {
        name.truncate(nameEnd);
    }

    QByteArray suffix = p.mid(25, 20);
    const int suffixEnd = suffix.indexOf('\0');
    if (suffixEnd >= 0) {
        suffix.truncate(suffixEnd);
    }

    quint32 git = 0;
    for (int i = 0; i < 4; i++) {
        git = (git << 8) | quint8(p.at(45 + i));
    }
    quint32 tickRate = 0;
    for (int i = 0; i < 4; i++) {
        tickRate = (tickRate << 8) | quint8(p.at(49 + i));
    }
    quint32 caps = 0;
    for (int i = 0; i < 4; i++) {
        caps = (caps << 8) | quint8(p.at(53 + i));
    }

    QJsonObject pkg;
    pkg["name"] = QString::fromLatin1(name);
    pkg["version"] = QString("%1.%2.%3")
                         .arg(quint8(p.at(22)))
                         .arg(quint8(p.at(23)))
                         .arg(quint8(p.at(24)));
    pkg["suffix"] = QString::fromLatin1(suffix);
    pkg["git"] = QString("%1").arg(git, 8, 16, QChar('0'));
    pkg["tick_rate_hz"] = double(tickRate);
    pkg["recorder_capable"] = (caps & 0x80000000u) != 0;

    mPkgInfo = pkg;
    mHaveInfo = true;

    return maybeHeader(hostEpochMs);
}

PackageRtDecoder::Result PackageRtDecoder::handleSample(const QByteArray &p, qint64 hostEpochMs)
{
    if (!mHaveIds || mSuppressSamples) {
        return Result();
    }

    if (p.size() < 10) {
        QJsonObject extra;
        extra["expected"] = 10;
        extra["actual"] = p.size();
        mSuppressSamples = true;
        return errorResult(kErrFrameLayout, extra, hostEpochMs);
    }

    const quint8 mask = quint8(p.at(0));
    const bool running = (mask & 0x01) != 0;
    const bool charging = (mask & 0x02) != 0;
    const bool hasAlerts = (mask & 0x04) != 0;

    const int expected = 10
        + 2 * mIdleIds.size()
        + (running ? 2 * mRuntimeIds.size() : 0)
        + (charging ? 4 : 0)
        + (hasAlerts ? 9 : 0);

    // A shorter frame fails loud; a longer one passes, since a newer Refloat may append to the
    // trailer.
    if (p.size() < expected) {
        QJsonObject extra;
        extra["expected"] = expected;
        extra["actual"] = p.size();
        mSuppressSamples = true;
        return errorResult(kErrFrameLayout, extra, hostEpochMs);
    }

    const quint8 extraFlags = quint8(p.at(1));

    int ind = 2;
    quint32 ticks = 0;
    for (int i = 0; i < 4; i++) {
        ticks = (ticks << 8) | quint8(p.at(ind++));
    }
    quint32 stateFlags = 0;
    for (int i = 0; i < 4; i++) {
        stateFlags = (stateFlags << 8) | quint8(p.at(ind++));
    }

    QJsonObject o;
    o["type"] = "sample";
    o["t"] = hostEpochMs;
    o["pkg_ticks"] = double(ticks);

    // Enumerated fields ship as integers: Refloat owns those enums, and a name table here would
    // be a copy free to drift.
    o["mode"] = int((stateFlags >> 28) & 0x3);
    o["state"] = int((stateFlags >> 24) & 0x3);
    o["footpad"] = int((stateFlags >> 22) & 0x3);
    o["charging"] = ((stateFlags >> 21) & 0x1) != 0;
    o["fatal_error"] = ((stateFlags >> 20) & 0x1) != 0;
    o["darkride"] = ((stateFlags >> 17) & 0x1) != 0;
    o["wheelslip"] = ((stateFlags >> 16) & 0x1) != 0;
    o["sat"] = int((stateFlags >> 12) & 0xF);
    o["stop_condition"] = int((stateFlags >> 8) & 0xF);
    o["beep_reason"] = int(stateFlags & 0xFF);
    o["state_flags"] = QString("0x%1").arg(stateFlags, 8, 16, QChar('0'));
    o["recording"] = (extraFlags & 0x01) != 0;

    // Keys are the board's own field-id strings, so this file holds no field table to drift
    // from Refloat's rt_data.h.
    for (int i = 0; i < mIdleIds.size(); i++) {
        const quint16 raw = (quint16(quint8(p.at(ind))) << 8) | quint8(p.at(ind + 1));
        ind += 2;
        o[mIdleIds.at(i)] = double(float16ToFloat(raw));
    }

    if (running) {
        for (int i = 0; i < mRuntimeIds.size(); i++) {
            const quint16 raw = (quint16(quint8(p.at(ind))) << 8) | quint8(p.at(ind + 1));
            ind += 2;
            o[mRuntimeIds.at(i)] = double(float16ToFloat(raw));
        }
    }

    if (charging) {
        const quint16 cur = (quint16(quint8(p.at(ind))) << 8) | quint8(p.at(ind + 1));
        ind += 2;
        const quint16 volt = (quint16(quint8(p.at(ind))) << 8) | quint8(p.at(ind + 1));
        ind += 2;
        o["charging.current"] = double(float16ToFloat(cur));
        o["charging.voltage"] = double(float16ToFloat(volt));
    }

    if (hasAlerts) {
        quint32 alerts = 0;
        for (int i = 0; i < 4; i++) {
            alerts = (alerts << 8) | quint8(p.at(ind++));
        }
        ind += 4;   // reserved
        o["alerts"] = double(alerts);
        o["fw_fault"] = int(quint8(p.at(ind++)));
    }

    Result r;
    r.kind = SampleLine;
    r.line = toLine(o);
    r.state = int((stateFlags >> 24) & 0x3);
    return r;
}

PackageRtDecoder::Result PackageRtDecoder::maybeHeader(qint64 hostEpochMs)
{
    if (!isReady()) {
        return Result();
    }

    QJsonArray idle;
    for (int i = 0; i < mIdleIds.size(); i++) {
        idle.append(mIdleIds.at(i));
    }
    QJsonArray runtime;
    for (int i = 0; i < mRuntimeIds.size(); i++) {
        runtime.append(mRuntimeIds.at(i));
    }

    QJsonObject o;
    o["type"] = "header";
    // onewheel's esp_tof/tools/align_logs.py reads these lines; a schema change is a change to
    // that contract.
    o["schema"] = 1;
    o["t"] = hostEpochMs;
    o["pkg"] = mPkgInfo;
    o["fields_idle"] = idle;
    o["fields_runtime"] = runtime;

    Result r;
    r.kind = HeaderLine;
    r.line = toLine(o);
    return r;
}

PackageRtDecoder::Result PackageRtDecoder::errorResult(const QString &what,
                                                       const QJsonObject &extra,
                                                       qint64 hostEpochMs)
{
    QJsonObject o = extra;
    o["type"] = "error";
    o["t"] = hostEpochMs;
    o["error"] = what;

    Result r;
    r.kind = ErrorLine;
    r.line = toLine(o);
    return r;
}
