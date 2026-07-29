#include "httpstatsserver.h"
#include <QHostAddress>
#include <QJsonObject>
#include <QJsonDocument>
#include <QUrl>
#include <QUrlQuery>

static constexpr int kPollIntervalMs   = 200;  // 5 Hz
static constexpr int kClientIdleTimeMs = 5000; // stop polling if no client poll within this window
static constexpr int kDefaultRtRateHz     = 10;
static constexpr int kMinRtRateHz         = 1;
static constexpr int kMaxRtRateHz         = 100;
static constexpr int kStreamBufferCapByte = 256 * 1024;

HttpStatsServer::HttpStatsServer(QObject *parent) : QObject(parent)
{
    mServer = new QTcpServer(this);
    mPollTimer = new QTimer(this);
    mConnected = false;
    mHaveValues = false;
    mTargetRateHz = kDefaultRtRateHz;
    mSinksWereActive = false;

    connect(mServer, &QTcpServer::newConnection, this, &HttpStatsServer::newConnection);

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
    bool res = mServer->listen(QHostAddress::LocalHost, port);
    if (res) {
        mPollTimer->start();
    }
    return res;
}

void HttpStatsServer::stopServer()
{
    mPollTimer->stop();
    for (int i = 0; i < mStreamClients.size(); i++) {
        mStreamClients.at(i).sock->disconnectFromHost();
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

bool HttpStatsServer::sinksActive() const
{
    return !mStreamClients.isEmpty();
}

int HttpStatsServer::targetRateHz() const
{
    return mTargetRateHz;
}

void HttpStatsServer::setHeaderLine(const QByteArray &line)
{
    mHeaderLine = line;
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
    for (int i = 0; i < mStreamClients.size(); i++) {
        StreamClient &c = mStreamClients[i];

        if (c.sock->bytesToWrite() > kStreamBufferCapByte) {
            c.dropped++;
            continue;
        }

        if (c.dropped > 0) {
            // A dropped-lines notice is its own line, so sample lines stay byte-identical
            // across every sink.
            QByteArray notice = "{\"type\":\"event\",\"event\":\"dropped\",\"n\":";
            notice += QByteArray::number(qulonglong(c.dropped));
            notice += "}\n";
            c.sock->write(notice);
            c.dropped = 0;
        }

        c.sock->write(line);
    }
}

void HttpStatsServer::handleRtRequest(QTcpSocket *sock, const QByteArray &request)
{
    const QByteArray target = request.mid(4, request.indexOf(' ', 4) - 4);
    const QUrlQuery query(QUrl::fromEncoded(target).query());

    if (query.hasQueryItem("hz")) {
        bool ok = false;
        const int hz = query.queryItemValue("hz").toInt(&ok);
        if (ok) {
            mTargetRateHz = qBound(kMinRtRateHz, hz, kMaxRtRateHz);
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
        sock->write("{\"type\":\"event\",\"event\":\"waiting\"}\n");
    }

    emitSinksActive();
}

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

            if (path == "/rt") {
                handleRtRequest(sock, req);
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

            QByteArray body = buildJson();
            QByteArray resp = "HTTP/1.1 200 OK\r\n";
            resp += "Content-Type: application/json\r\n";
            resp += "Access-Control-Allow-Origin: *\r\n";
            resp += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
            resp += "Connection: close\r\n\r\n";
            resp += body;
            sock->write(resp);
            sock->flush();
            sock->disconnectFromHost();
        });
        connect(sock, &QTcpSocket::disconnected, sock, &QTcpSocket::deleteLater);
    }
}
