#include "httpstatsserver.h"
#include "packagertdecoder.h"
#include <QHostAddress>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUrl>
#include <QUrlQuery>
#include <QDir>
#include <QDateTime>

static constexpr int kPollIntervalMs   = 200;
// Polling stops once no / or /stats client has asked within this window, so a closed watch
// app costs zero BLE traffic.
static constexpr int kClientIdleTimeMs = 5000;
static constexpr int kDefaultRtRateHz     = 10;
static constexpr int kMinRtRateHz         = 1;
static constexpr int kMaxRtRateHz         = 100;
static constexpr int kStreamBufferCapByte = 256 * 1024;

// /term. The command is sent only after a fresh sample shows the board not running; no
// sample inside the wait refuses too, so the check fails closed. A reply is complete once
// the board's prints pause for the quiet window, and never later than the cap: a multi-line
// reply arrives one packet per line, and BLE spaces them unpredictably.
static constexpr int kTermSampleWaitMs    = 500;
static constexpr int kTermQuietMs         = 250;
static constexpr int kTermCapMs           = 2000;
static constexpr int kRefloatStateRunning = 3;   // Refloat RunState STATE_RUNNING

// ------------------------------------------------------------------
// HTTP replies
// ------------------------------------------------------------------

static QByteArray httpReason(int status)
{
    switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 409: return "Conflict";
    case 423: return "Locked";
    case 503: return "Service Unavailable";
    default:  return "";
    }
}

static void writeJson(QTcpSocket *sock, int status, const QByteArray &json)
{
    QByteArray resp = "HTTP/1.1 " + QByteArray::number(status) + " " + httpReason(status) + "\r\n";
    resp += "Content-Type: application/json\r\n";
    resp += "Access-Control-Allow-Origin: *\r\n";
    resp += "Content-Length: " + QByteArray::number(json.size()) + "\r\n";
    resp += "Connection: close\r\n\r\n";
    resp += json;
    sock->write(resp);
    sock->flush();
    sock->disconnectFromHost();
}

static QByteArray errorJson(const char *error)
{
    QJsonObject o;
    o["error"] = error;
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

// ------------------------------------------------------------------
// Server lifecycle
// ------------------------------------------------------------------

HttpStatsServer::HttpStatsServer(QObject *parent) : QObject(parent)
{
    mServer = new QTcpServer(this);
    mPollTimer = new QTimer(this);
    mConnected = false;
    mHaveValues = false;
    mTargetRateHz = kDefaultRtRateHz;
    mSinksWereActive = false;
    mRecordLines = 0;
    mTerm.sock = nullptr;

    connect(mServer, &QTcpServer::newConnection, this, &HttpStatsServer::newConnection);

    mTermSampleTimer = new QTimer(this);
    mTermSampleTimer->setSingleShot(true);
    mTermSampleTimer->setInterval(kTermSampleWaitMs);
    connect(mTermSampleTimer, &QTimer::timeout, this, [this]() {
        QJsonObject o;
        o["error"] = "no sample from board";
        respondTerm(503, o);
    });

    const auto finishTerm = [this]() {
        QJsonObject o;
        o["cmd"] = mTerm.cmd;
        o["state"] = mTerm.state;
        QJsonArray lines;
        for (const QString &l : mTerm.lines) {
            lines.append(l);
        }
        o["lines"] = lines;
        respondTerm(200, o);
    };
    mTermQuietTimer = new QTimer(this);
    mTermQuietTimer->setSingleShot(true);
    mTermQuietTimer->setInterval(kTermQuietMs);
    connect(mTermQuietTimer, &QTimer::timeout, this, finishTerm);
    mTermCapTimer = new QTimer(this);
    mTermCapTimer->setSingleShot(true);
    mTermCapTimer->setInterval(kTermCapMs);
    connect(mTermCapTimer, &QTimer::timeout, this, finishTerm);

    mPollTimer->setInterval(kPollIntervalMs);
    connect(mPollTimer, &QTimer::timeout, this, [this]() {
        if (mConnected && mLastClientPoll.isValid() && mLastClientPoll.elapsed() < kClientIdleTimeMs) {
            emit pollRequested();
        }
    });
}

bool HttpStatsServer::startServer(int port)
{
    if (mServer->isListening()) {
        return true;
    }
    // Loopback only, so nothing leaves the phone and watch: the bind is the one thing making
    // the endpoints' missing auth and permissive CORS safe. If PebbleKit JS ever loses
    // cross-app loopback, the fallback is AnyIPv4 with the bridge on the phone's LAN IP, which
    // trades that safety away and brings Android's LAN-permission prompt.
    bool res = mServer->listen(QHostAddress::LocalHost, port);
    if (res) {
        mPollTimer->start();
    }
    return res;
}

void HttpStatsServer::stopServer()
{
    mPollTimer->stop();
    int i = 0;
    while (i < mStreamClients.size()) {
        QTcpSocket * const sock = mStreamClients.at(i).sock;
        sock->disconnectFromHost();
        // disconnectFromHost() can synchronously emit disconnected() when there's no
        // pending write buffer, reentering removeStreamClient() and shifting the list
        // down by one. Only advance if this entry is still the one we just processed;
        // otherwise whatever shifted into i is visited next instead of being skipped.
        if (i < mStreamClients.size() && mStreamClients.at(i).sock == sock) {
            i++;
        }
    }
    mStreamClients.clear();
    emitSinksActive();
    mServer->close();
}

bool HttpStatsServer::isServerRunning() const
{
    return mServer->isListening();
}

QString HttpStatsServer::errorString() const
{
    return mServer->errorString();
}

// ------------------------------------------------------------------
// /stats
// ------------------------------------------------------------------

void HttpStatsServer::setValues(const SETUP_VALUES &values)
{
    mValues = values;
    mHaveValues = true;
    mValueAge.restart();
}

void HttpStatsServer::setConnected(bool connected)
{
    mConnected = connected;
}

// pebble_vesc's src/pkjs/index.js in onewheel retypes these keys.
QByteArray HttpStatsServer::buildJson() const
{
    QJsonObject o;
    o["connected"]     = mConnected;
    o["age_ms"]        = (mHaveValues && mValueAge.isValid()) ? (double)mValueAge.elapsed() : -1.0;
    o["fault"]         = (int)mValues.fault_code;
    o["fault_str"]     = mValues.fault_str.isEmpty() ? "FAULT_CODE_NONE" : mValues.fault_str;
    o["speed_ms"]      = mValues.speed;
    o["duty"]          = mValues.duty_now;
    o["battery_level"] = mValues.battery_level;
    o["v_in"]          = mValues.v_in;
    o["current_motor"] = mValues.current_motor;
    o["current_in"]    = mValues.current_in;
    o["temp_fet"]      = mValues.temp_mos;
    o["temp_motor"]    = mValues.temp_motor;
    o["wh_used"]       = mValues.watt_hours;
    o["wh_charged"]    = mValues.watt_hours_charged;
    o["battery_wh"]    = mValues.battery_wh;
    o["trip_m"]        = mValues.tachometer_abs;
    o["odometer_m"]    = (double)mValues.odometer;
    o["num_vescs"]     = mValues.num_vescs;
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

// ------------------------------------------------------------------
// Telemetry sinks
// ------------------------------------------------------------------

bool HttpStatsServer::sinksActive() const
{
    return !mStreamClients.isEmpty() || mRecordFile.isOpen();
}

int HttpStatsServer::targetRateHz() const
{
    return mTargetRateHz;
}

void HttpStatsServer::setTargetRateHz(int hz)
{
    mTargetRateHz = qBound(kMinRtRateHz, hz, kMaxRtRateHz);
}

void HttpStatsServer::setHeaderLine(const QByteArray &line)
{
    // Caches only. A caller that also wants this line in an already-open record file (or
    // sent to stream clients) calls publishLine() itself — writing it here too would
    // double it up whenever a recording is open when a handshake completes.
    mHeaderLine = line;
}

bool HttpStatsServer::openRecordFile(QString outDirectory)
{
    if (isRecordOpen()) {
        closeRecordFile();
    }

    if (outDirectory.startsWith("file:/")) {
        outDirectory.remove(0, 6);
    }

    if (!QDir(outDirectory).exists()) {
        QDir().mkpath(outDirectory);
    }

    if (!QDir(outDirectory).exists()) {
        return false;
    }

    const QDateTime d = QDateTime::currentDateTime();
    mRecordFile.setFileName(QString("%1/refloat-rt-%2-%3.ndjson")
                                .arg(outDirectory)
                                .arg(d.toString("yyyyMMdd"))
                                .arg(d.toString("HHmmss")));

    if (!mRecordFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }

    mRecordLines = 0;

    if (!mHeaderLine.isEmpty()) {
        if (!writeRecordLine(mHeaderLine)) {
            return false;
        }
    }

    emitSinksActive();
    return true;
}

void HttpStatsServer::closeRecordFile()
{
    if (mRecordFile.isOpen()) {
        mRecordFile.flush();
        mRecordFile.close();
    }
    emitSinksActive();
}

bool HttpStatsServer::writeRecordLine(const QByteArray &line)
{
    // Compare against line.size() rather than checking for a negative return: a partial
    // write (e.g. disk full mid-line) returns a non-negative count that is still a failure,
    // and would otherwise leave one truncated line mid-file.
    const qint64 written = mRecordFile.write(line);
    if (written != line.size()) {
        const QString reason = mRecordFile.errorString();
        closeRecordFile();
        emit recordFailed(reason.isEmpty() ? QString("telemetry file write failed") : reason);
        return false;
    }
    mRecordLines++;
    return true;
}

bool HttpStatsServer::isRecordOpen() const
{
    return mRecordFile.isOpen();
}

QString HttpStatsServer::recordFilePath() const
{
    return mRecordFile.fileName();
}

quint64 HttpStatsServer::recordLineCount() const
{
    return mRecordLines;
}

quint64 HttpStatsServer::recordByteCount() const
{
    return mRecordFile.isOpen() ? quint64(mRecordFile.pos()) : 0;
}

void HttpStatsServer::emitSinksActive()
{
    const bool active = sinksActive();
    if (active != mSinksWereActive) {
        mSinksWereActive = active;
        emit sinksActiveChanged(active);
    }
}

void HttpStatsServer::removeStreamClient(QTcpSocket *sock)
{
    for (int i = 0; i < mStreamClients.size(); i++) {
        if (mStreamClients.at(i).sock == sock) {
            mStreamClients.removeAt(i);
            break;
        }
    }
    emitSinksActive();
}

void HttpStatsServer::publishLine(const QByteArray &line)
{
    // sock->write() below can synchronously trigger sock's disconnected() signal (e.g. the
    // peer already closed its end), reentering removeStreamClient() and removing this entry
    // from mStreamClients mid-loop. So each iteration reads what it needs into locals before
    // writing, and never dereferences a container reference afterwards; the container is
    // only touched again once we've checked whether this entry is still there.
    int i = 0;
    while (i < mStreamClients.size()) {
        QTcpSocket * const sock = mStreamClients.at(i).sock;
        const quint64 dropped = mStreamClients.at(i).dropped;

        if (sock->bytesToWrite() > kStreamBufferCapByte) {
            mStreamClients[i].dropped = dropped + 1;
            i++;
            continue;
        }

        if (dropped > 0) {
            // A dropped-lines notice is its own line, so sample lines stay byte-identical
            // across every sink.
            QJsonObject n;
            n["n"] = double(dropped);
            sock->write(PackageRtDecoder::eventLine(
                "dropped", QDateTime::currentMSecsSinceEpoch(), n));
        }

        sock->write(line);

        // If this client is still at i, clear its dropped count and move to the next one;
        // if it was removed by a reentrant disconnect above, don't advance — whatever
        // shifted into i is the next client to process, not one to skip.
        if (i < mStreamClients.size() && mStreamClients.at(i).sock == sock) {
            mStreamClients[i].dropped = 0;
            i++;
        }
    }

    if (mRecordFile.isOpen()) {
        // A failed write means a full or unwritable target; writeRecordLine() closes the
        // file and emits recordFailed() rather than truncating a capture silently.
        writeRecordLine(line);
    }
}

void HttpStatsServer::handleRtRequest(QTcpSocket *sock, const QByteArray &request)
{
    // A second GET /rt on a socket already registered as a stream client (e.g. a client
    // resending the request on a still-open connection) must not register it twice —
    // that would double every response header, event and sample line sent to it.
    for (int i = 0; i < mStreamClients.size(); i++) {
        if (mStreamClients.at(i).sock == sock) {
            return;
        }
    }

    const QByteArray target = request.mid(4, request.indexOf(' ', 4) - 4);
    const QUrlQuery query(QUrl::fromEncoded(target).query());

    if (query.hasQueryItem("hz")) {
        bool ok = false;
        const int hz = query.queryItemValue("hz").toInt(&ok);
        if (ok) {
            setTargetRateHz(hz);
        }
    }

    QByteArray resp = "HTTP/1.1 200 OK\r\n";
    resp += "Content-Type: application/x-ndjson\r\n";
    resp += "Access-Control-Allow-Origin: *\r\n";
    resp += "Cache-Control: no-store\r\n";
    resp += "Connection: close\r\n\r\n";
    sock->write(resp);

    StreamClient c;
    c.sock = sock;
    c.dropped = 0;
    mStreamClients.append(c);

    connect(sock, &QTcpSocket::disconnected, this, [this, sock]() {
        removeStreamClient(sock);
    });

    if (!mHeaderLine.isEmpty()) {
        sock->write(mHeaderLine);
    } else {
        sock->write(PackageRtDecoder::eventLine("waiting", QDateTime::currentMSecsSinceEpoch()));
    }

    emitSinksActive();
}

// ------------------------------------------------------------------
// Request routing
// ------------------------------------------------------------------

void HttpStatsServer::newConnection()
{
    while (mServer->hasPendingConnections()) {
        QTcpSocket *sock = mServer->nextPendingConnection();

        connect(sock, &QTcpSocket::readyRead, sock, [this, sock]() {
            QByteArray req = sock->readAll();
            if (!req.startsWith("GET")) {
                sock->disconnectFromHost();
                return;
            }

            const int pathStart = 4;
            const int pathEnd = req.indexOf(' ', pathStart);
            QByteArray path = req.mid(pathStart, pathEnd - pathStart);
            const int q = path.indexOf('?');
            if (q >= 0) {
                path.truncate(q);
            }

            // /rt runs off the interface's own poll timer and returns before the client-poll
            // stamp below, so an /rt recorder alone leaves /stats stale.
            if (path == "/rt") {
                handleRtRequest(sock, req);
                return;
            }

            if (path == "/term") {
                handleTermRequest(sock, req);
                return;
            }

            if (path != "/" && path != "/stats") {
                QByteArray resp = "HTTP/1.1 404 Not Found\r\n";
                resp += "Content-Length: 0\r\n";
                resp += "Connection: close\r\n\r\n";
                sock->write(resp);
                sock->flush();
                sock->disconnectFromHost();
                return;
            }

            mLastClientPoll.restart();
            writeJson(sock, 200, buildJson());
        });
        connect(sock, &QTcpSocket::disconnected, sock, &QTcpSocket::deleteLater);
    }
}

// ------------------------------------------------------------------
// /term
// ------------------------------------------------------------------

void HttpStatsServer::handleTermRequest(QTcpSocket *sock, const QByteArray &request)
{
    const QByteArray target = request.mid(4, request.indexOf(' ', 4) - 4);
    const QString cmd =
        QUrlQuery(QUrl::fromEncoded(target)).queryItemValue("cmd", QUrl::FullyDecoded).trimmed();

    if (cmd.isEmpty()) {
        writeJson(sock, 400, errorJson("missing cmd"));
        return;
    }
    if (!mConnected) {
        writeJson(sock, 503, errorJson("no board connected"));
        return;
    }
    if (mTerm.sock) {
        writeJson(sock, 409, errorJson("command pending"));
        return;
    }

    mTerm.sock = sock;
    mTerm.cmd = cmd;
    mTerm.state = -1;
    mTerm.sent = false;
    mTerm.lines.clear();

    // A client that hangs up while its request is pending withdraws it: nothing is sent
    // if the sample has not come back yet, and a reply already in flight is discarded.
    connect(sock, &QTcpSocket::disconnected, this, [this, sock]() {
        if (mTerm.sock == sock) {
            mTermSampleTimer->stop();
            mTermQuietTimer->stop();
            mTermCapTimer->stop();
            mTerm.sock = nullptr;
        }
    });

    mTermSampleTimer->start();
    emit sampleRequested();
}

void HttpStatsServer::sampleDecoded(int state)
{
    if (!mTerm.sock || mTerm.sent) {
        return;
    }
    mTermSampleTimer->stop();
    mTerm.state = state;

    if (state == kRefloatStateRunning) {
        QJsonObject o;
        o["error"] = "board running";
        o["state"] = state;
        respondTerm(423, o);
        return;
    }

    mTerm.sent = true;
    mTermQuietTimer->start();
    mTermCapTimer->start();
    emit terminalRequested(mTerm.cmd);
}

void HttpStatsServer::terminalPrint(const QString &text)
{
    if (!mTerm.sock || !mTerm.sent) {
        return;
    }
    for (const QString &line : text.split('\n')) {
        if (!line.isEmpty()) {
            mTerm.lines.append(line);
        }
    }
    mTermQuietTimer->start();
}

void HttpStatsServer::respondTerm(int status, const QJsonObject &body)
{
    QTcpSocket * const sock = mTerm.sock;
    if (!sock) {
        return;
    }
    // Clear the slot before writing: the write can synchronously deliver disconnected(),
    // and that handler must see the request as already retired.
    mTermSampleTimer->stop();
    mTermQuietTimer->stop();
    mTermCapTimer->stop();
    mTerm.sock = nullptr;
    writeJson(sock, status, QJsonDocument(body).toJson(QJsonDocument::Compact));
}
