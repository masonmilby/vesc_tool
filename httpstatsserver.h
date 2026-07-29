#ifndef HTTPSTATSSERVER_H
#define HTTPSTATSSERVER_H

#include <QObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QElapsedTimer>
#include <QTimer>
#include <QList>
#include <QFile>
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
    void publishLine(const QByteArray &line);
    void setHeaderLine(const QByteArray &line);
    bool sinksActive() const;
    int targetRateHz() const;
    // Clamped to the same 1-100 Hz range as the /rt "hz" query parameter; whichever
    // sets it last wins, so the UI field and an HTTP client share one value.
    void setTargetRateHz(int hz);

    bool openRecordFile(QString outDirectory);
    void closeRecordFile();
    bool isRecordOpen() const;
    QString recordFilePath() const;
    quint64 recordLineCount() const;
    quint64 recordByteCount() const;

signals:
    void pollRequested();
    void sinksActiveChanged(bool active);
    // Emitted when a record-file write fails; the sink is already closed by the time this fires.
    void recordFailed(const QString &reason);

private slots:
    void newConnection();

private:
    struct StreamClient {
        QTcpSocket *sock;
        quint64 dropped;
    };

    QByteArray buildJson() const;
    void handleRtRequest(QTcpSocket *sock, const QByteArray &request);
    void removeStreamClient(QTcpSocket *sock);
    void emitSinksActive();
    bool writeRecordLine(const QByteArray &line);

    QTcpServer *mServer;
    QTimer *mPollTimer;
    SETUP_VALUES mValues;
    QElapsedTimer mValueAge;
    QElapsedTimer mLastClientPoll;
    bool mConnected;
    bool mHaveValues;

    QList<StreamClient> mStreamClients;
    QByteArray mHeaderLine;
    int mTargetRateHz;
    bool mSinksWereActive;

    QFile mRecordFile;
    quint64 mRecordLines;
};

#endif // HTTPSTATSSERVER_H
