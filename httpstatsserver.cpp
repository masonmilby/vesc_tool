#include "httpstatsserver.h"
#include <QHostAddress>
#include <QJsonObject>
#include <QJsonDocument>

static constexpr int kPollIntervalMs   = 200;  // 5 Hz
static constexpr int kClientIdleTimeMs = 5000; // stop polling if no client poll within this window

HttpStatsServer::HttpStatsServer(QObject *parent) : QObject(parent)
{
    mServer = new QTcpServer(this);
    mPollTimer = new QTimer(this);
    mConnected = false;
    mHaveValues = false;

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
