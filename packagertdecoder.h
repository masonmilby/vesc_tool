#ifndef PACKAGERTDECODER_H
#define PACKAGERTDECODER_H

#include <QByteArray>
#include <QJsonObject>
#include <QStringList>

// Decodes Refloat's custom-app-data realtime channel into finished NDJSON lines.
//
// This class is the only place that knows Refloat's frame layout. It depends on QtCore
// alone so that tests/ can link it without the rest of VESC Tool.
class PackageRtDecoder
{
public:
    enum ResultKind {
        NoResult,
        HeaderLine,
        SampleLine,
        ErrorLine
    };

    struct Result {
        ResultKind kind;
        QByteArray line;
        int state;   // Refloat RunState read from a SampleLine's state flags; -1 for any other kind

        Result() : kind(NoResult), state(-1) {}
    };

    PackageRtDecoder();

    // Feed every customAppDataReceived payload here. Non-Refloat messages and messages we
    // do not consume yield NoResult.
    Result handleAppData(const QByteArray &data, qint64 hostEpochMs);

    // Forget the cached package info and field ids. Call on disconnect: the next connection
    // may be a different build with a different field set.
    void reset();

    bool isReady() const;
    // True once a frame-layout mismatch has suppressed sample decoding; only a fresh id
    // list (handleAppData with a command-32 payload) or reset() clears it.
    bool isSuppressed() const;
    QStringList idleIds() const;
    QStringList runtimeIds() const;

    // The last header line built, so a stream client connecting mid-session gets one.
    QByteArray lastHeaderLine() const;

    // Refloat's custom-app-data package id; also used outside this class to gate raw dumps.
    static const quint8 kPackageId = 101;

    static QByteArray requestInfo();
    static QByteArray requestIds();
    static QByteArray requestSample();

    static QByteArray eventLine(const QString &event, qint64 hostEpochMs);

    static float float16ToFloat(quint16 h);

private:
    Result handleInfo(const QByteArray &p, qint64 hostEpochMs);
    Result handleIds(const QByteArray &p, qint64 hostEpochMs);
    Result handleSample(const QByteArray &p, qint64 hostEpochMs);

    Result maybeHeader(qint64 hostEpochMs);
    Result errorResult(const QString &what, const QJsonObject &extra, qint64 hostEpochMs);

    static QByteArray toLine(const QJsonObject &o);
    static QStringList readStringList(const QByteArray &p, int *ind, bool *ok);

    bool mHaveInfo;
    bool mHaveIds;
    bool mSuppressSamples;
    QJsonObject mPkgInfo;
    QStringList mIdleIds;
    QStringList mRuntimeIds;
    QByteArray mLastHeaderLine;
};

#endif // PACKAGERTDECODER_H
