#include <QtTest>
#include <QTcpSocket>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>

#include "httpstatsserver.h"

static const int kPort = 65177;

// One GET against the server under test, collected until the server closes the socket.
struct Client {
    explicit Client(const QByteArray &path)
    {
        QObject::connect(&sock, &QTcpSocket::readyRead, [this]() { buf += sock.readAll(); });
        QObject::connect(&sock, &QTcpSocket::disconnected, [this]() { done = true; });
        QObject::connect(&sock, &QTcpSocket::connected, [this, path]() {
            sock.write("GET " + path + " HTTP/1.1\r\nHost: localhost\r\n\r\n");
        });
        sock.connectToHost(QHostAddress::LocalHost, kPort);
    }
    int status() const { return buf.mid(9, 3).toInt(); }
    QJsonObject body() const
    {
        return QJsonDocument::fromJson(buf.mid(buf.indexOf("\r\n\r\n") + 4)).object();
    }

    QTcpSocket sock;
    QByteArray buf;
    bool done = false;
};

class TstHttpStatsServer : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        server = new HttpStatsServer;
        QVERIFY(server->startServer(kPort));
        server->setConnected(true);
        sampleSpy = new QSignalSpy(server, &HttpStatsServer::sampleRequested);
        termSpy = new QSignalSpy(server, &HttpStatsServer::terminalRequested);
    }

    void cleanup()
    {
        delete termSpy;
        delete sampleSpy;
        server->stopServer();
        delete server;
    }

    void termRejectsMissingCmd()
    {
        Client c("/term");
        QTRY_VERIFY(c.done);
        QCOMPARE(c.status(), 400);
        QCOMPARE(sampleSpy->count(), 0);
    }

    void termRefusesWithoutBoard()
    {
        server->setConnected(false);
        Client c("/term?cmd=agr_cal%20status");
        QTRY_VERIFY(c.done);
        QCOMPARE(c.status(), 503);
        QCOMPARE(sampleSpy->count(), 0);
        QCOMPARE(termSpy->count(), 0);
    }

    void termRefusesWhileRunning()
    {
        Client c("/term?cmd=agr_cal%20status");
        QTRY_COMPARE(sampleSpy->count(), 1);
        server->sampleDecoded(3);
        QTRY_VERIFY(c.done);
        QCOMPARE(c.status(), 423);
        QCOMPARE(c.body()["error"].toString(), QString("board running"));
        QCOMPARE(termSpy->count(), 0);
    }

    void termRefusesWithoutSample()
    {
        Client c("/term?cmd=agr_cal%20status");
        QTRY_COMPARE(sampleSpy->count(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(c.done, 1500);
        QCOMPARE(c.status(), 503);
        QCOMPARE(termSpy->count(), 0);
    }

    void termSendsAndCollectsUntilQuiet()
    {
        Client c("/term?cmd=agr_cal%20status");
        QTRY_COMPARE(sampleSpy->count(), 1);
        server->sampleDecoded(2);
        QTRY_COMPARE(termSpy->count(), 1);
        QCOMPARE(termSpy->at(0).at(0).toString(), QString("agr_cal status"));

        QTest::qWait(200);
        server->terminalPrint("fit: r2=0.98 span=31.2\n");   // inside the initial quiet window
        QTest::qWait(150);
        QVERIFY(!c.done);   // past that window: only the print's restart keeps the reply open
        server->terminalPrint("lag=12 ms\n");
        QTRY_VERIFY_WITH_TIMEOUT(c.done, 1500);

        QCOMPARE(c.status(), 200);
        const QJsonObject body = c.body();
        QCOMPARE(body["cmd"].toString(), QString("agr_cal status"));
        QCOMPARE(body["state"].toInt(), 2);
        const QJsonArray lines = body["lines"].toArray();
        QCOMPARE(lines.size(), 2);
        QCOMPARE(lines.at(0).toString(), QString("fit: r2=0.98 span=31.2"));
        QCOMPARE(lines.at(1).toString(), QString("lag=12 ms"));
    }

    void termCapsAChattyReply()
    {
        Client c("/term?cmd=agr_cal%20status");
        QTRY_COMPARE(sampleSpy->count(), 1);
        server->sampleDecoded(2);
        QTRY_COMPARE(termSpy->count(), 1);

        QTimer chatter;
        chatter.setInterval(100);
        connect(&chatter, &QTimer::timeout, [this]() { server->terminalPrint("tick\n"); });
        QElapsedTimer elapsed;
        elapsed.start();
        chatter.start();
        QTRY_VERIFY_WITH_TIMEOUT(c.done, 3000);
        chatter.stop();

        QCOMPARE(c.status(), 200);
        QVERIFY(elapsed.elapsed() >= 1900);
        QVERIFY(elapsed.elapsed() < 2600);
        QVERIFY(c.body()["lines"].toArray().size() >= 15);
    }

    void termOneCommandAtATime()
    {
        Client first("/term?cmd=agr_cal%20status");
        QTRY_COMPARE(sampleSpy->count(), 1);
        Client second("/term?cmd=agr_cal%20start");
        QTRY_VERIFY(second.done);
        QCOMPARE(second.status(), 409);

        server->sampleDecoded(3);
        QTRY_VERIFY(first.done);
        QCOMPARE(first.status(), 423);
    }

private:
    HttpStatsServer *server = nullptr;
    QSignalSpy *sampleSpy = nullptr;
    QSignalSpy *termSpy = nullptr;
};

QTEST_MAIN(TstHttpStatsServer)

#include "tst_httpstatsserver.moc"
