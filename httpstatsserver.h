#ifndef HTTPSTATSSERVER_H
#define HTTPSTATSSERVER_H

#include <QObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QElapsedTimer>
#include <QTimer>
#include "datatypes.h"

// Minimal localhost HTTP/1.1 server that serves the latest decoded SETUP_VALUES
// as JSON in response to any GET request. Bound to 127.0.0.1 only. Drives its
// own polling via the pollRequested() signal while a client is actively polling.
class HttpStatsServer : public QObject
{
    Q_OBJECT
public:
    explicit HttpStatsServer(QObject *parent = nullptr);

    bool startServer(int port);
    void stopServer();
    bool isServerRunning() const;
    QString errorString() const;

    void setValues(const SETUP_VALUES &values);
    void setConnected(bool connected);

signals:
    void pollRequested();

private slots:
    void newConnection();

private:
    QByteArray buildJson() const;

    QTcpServer *mServer;
    QTimer *mPollTimer;
    SETUP_VALUES mValues;
    QElapsedTimer mValueAge;
    QElapsedTimer mLastClientPoll;
    bool mConnected;
    bool mHaveValues;
};

#endif // HTTPSTATSSERVER_H
