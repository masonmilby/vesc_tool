#include "packagertdecoder.h"

#include <QJsonDocument>
#include <string.h>

static const quint8 kPackageId = 101;
static const quint8 kCmdInfo = 0;
static const quint8 kCmdRealtimeData = 31;
static const quint8 kCmdRealtimeDataIds = 32;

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
    mLastHeaderLine.clear();
}

bool PackageRtDecoder::isReady() const
{
    return mHaveInfo && mHaveIds;
}

QStringList PackageRtDecoder::idleIds() const
{
    return mIdleIds;
}

QStringList PackageRtDecoder::runtimeIds() const
{
    return mRuntimeIds;
}

QByteArray PackageRtDecoder::lastHeaderLine() const
{
    return mLastHeaderLine;
}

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

QByteArray PackageRtDecoder::eventLine(const QString &event, qint64 hostEpochMs)
{
    QJsonObject o;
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

PackageRtDecoder::Result PackageRtDecoder::handleIds(const QByteArray &p, qint64 hostEpochMs)
{
    int ind = 0;
    bool ok = false;

    const QStringList idle = readStringList(p, &ind, &ok);
    if (!ok) {
        return errorResult("truncated id list", QJsonObject(), hostEpochMs);
    }

    const QStringList runtime = readStringList(p, &ind, &ok);
    if (!ok) {
        return errorResult("truncated id list", QJsonObject(), hostEpochMs);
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

// Filled in by Task 3.
PackageRtDecoder::Result PackageRtDecoder::handleInfo(const QByteArray &p, qint64 hostEpochMs)
{
    Q_UNUSED(p)
    Q_UNUSED(hostEpochMs)
    return Result();
}

// Filled in by Task 2.
PackageRtDecoder::Result PackageRtDecoder::handleSample(const QByteArray &p, qint64 hostEpochMs)
{
    Q_UNUSED(p)
    Q_UNUSED(hostEpochMs)
    return Result();
}

// Filled in by Task 3.
PackageRtDecoder::Result PackageRtDecoder::maybeHeader(qint64 hostEpochMs)
{
    Q_UNUSED(hostEpochMs)
    return Result();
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
