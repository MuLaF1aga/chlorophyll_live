#include "../src/api.h"
#include "qt_wait.h"
#include <cstdio>
#include <stdexcept>

namespace {
void check(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}

// Keep successful and failed HTTP responses on persistent sockets, so the test
// can tell whether it was the client that replaced a connection.
struct Loopback : Api {
    QTcpServer server;
    QString base;
    QList<QTcpSocket *> requests;
    Loopback() {
        check(server.listen(QHostAddress::LocalHost), "listen");
        base = QString("http://127.0.0.1:%1").arg(server.serverPort());
        connect(&server, &QTcpServer::newConnection, &server, [this] {
            while (auto socket = server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, &server, [this, socket] {
                    const auto data = socket->peek(socket->bytesAvailable());
                    if (!data.contains("\r\n\r\n") || (data.startsWith("POST") && !data.endsWith("msg=local")))
                        return;
                    socket->readAll();
                    requests.append(socket);
                });
            }
        });
    }
    void get(QObject *owner, QString path, QUrlQuery params, Reply done) override {
        Api::get(owner, base + QUrl(path).path(), params, std::move(done));
    }
    QTcpSocket *next() {
        check(waitFor([&] { return !requests.isEmpty(); }), "missing request");
        return requests.takeFirst();
    }
    static void respond(QTcpSocket *socket, QByteArray body = R"({"code":0,"data":{"room_id":123}})", int status = 200) {
        check(socket->state() == QAbstractSocket::ConnectedState, "request lost its connection");
        socket->write("HTTP/1.1 " + QByteArray::number(status) + " Test\r\nConnection: keep-alive\r\nContent-Length: " +
                      QByteArray::number(body.size()) + "\r\n\r\n" + body);
    }
};

void checkPools() {
    Loopback api;
    int sent = 0, rooms = 0, errors = 0;
    auto sentReply = [&](QJsonObject, QString error) { error.isEmpty() ? ++sent : ++errors; };
    auto roomReply = [&](QJsonObject, QString error) { error.isEmpty() ? ++rooms : ++errors; };
    auto send = [&] {
        api.post(&api, api.base + "/msg/send", QUrlQuery({{"msg", "local"}}), sentReply,
                 QDeadlineTimer(1000, Qt::PreciseTimer));
        return api.next();
    };
    auto room = [&] {
        api.roomInfo(&api, "123", roomReply);
        return api.next();
    };
    auto info = room();
    api.respond(info);
    check(waitFor([&] { return rooms == 1; }), "room info");
    auto chat = send();
    check(chat != info, "chat must not reuse room info");
    api.respond(chat);
    check(waitFor([&] { return sent == 1; }), "first send");
    auto stalled = send();
    check(stalled == chat, "healthy sends reuse their connection");
    // Leave another *idle* socket in the same pool. Aborting only the stalled
    // HTTP/1.1 socket would leave this one available for reuse.
    auto sibling = send();
    api.respond(sibling);
    check(waitFor([&] { return sent == 2; }), "concurrent send");
    check(waitFor([&] { return sibling->state() == QAbstractSocket::UnconnectedState; }),
          "timeout must retire the entire chat pool");
    check(api.requests.isEmpty() && sent == 2, "expired POST is never replayed");
    check(errors == 0, "deadline abort must not race the caller's timeout message");
    auto fresh = send();
    check(fresh != chat && fresh != sibling, "next send uses a fresh connection");
    api.respond(fresh);
    check(waitFor([&] { return sent == 3; }), "next send succeeds");
    check(room() == info, "chat timeout preserves the room connection");
    api.respond(info, "unavailable", 503);
    auto replacement = api.next();
    check(replacement != info && replacement != fresh, "room retry uses a new pool");
    api.respond(replacement);
    check(waitFor([&] { return rooms == 2; }), "one completion after retry");
    check(send() == fresh, "room failure preserves chat connection");
    api.respond(fresh);
    check(waitFor([&] { return sent == 4; }), "chat still works");
    check(errors == 0, "no intermediate error was delivered");
}

void checkRoomRetry() {
    Loopback api;
    int successes = 0, failures = 0;
    auto done = [&](QJsonObject, QString error) { error.isEmpty() ? ++successes : ++failures; };
    api.roomInfo(&api, "123", done);
    api.roomInfo(&api, "123", done);
    auto slow = api.next();
    api.roomInfo(&api, "456", done);
    auto failed = api.next();
    api.respond(failed, "bad gateway", 502);
    auto fresh = api.next();
    check(fresh != slow && fresh != failed, "replace while another room is active");
    api.respond(fresh);
    check(waitFor([&] { return successes == 1; }), "other room recovers");
    api.respond(slow, "truncated");
    check(api.next() == fresh, "late failure cannot discard the recovered pool");
    api.respond(fresh);
    check(waitFor([&] { return successes == 3; }), "coalesced listeners each finish once");
    api.roomInfo(&api, "123", done, true);
    check(successes == 4 && api.requests.isEmpty(), "successful retry is cached");

    api.roomInfo(&api, "789", done);
    api.respond(api.next(), "{}", 503);
    api.respond(api.next(), "{}", 503);
    check(waitFor([&] { return failures == 1; }), "second failure returned to caller");
    api.roomInfo(&api, "789", done);
    api.respond(api.next(), R"({"code":-404,"message":"missing"})");
    check(waitFor([&] { return failures == 2; }), "business error is final");
    api.roomInfo(&api, "789", done);
    api.respond(api.next(), "{}", 429);
    check(waitFor([&] { return failures == 3; }), "rate limit is final");
    check(!waitFor([&] { return !api.requests.isEmpty(); }, 200), "no extra retry");
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        checkPools();
        checkRoomRetry();
        std::puts("PASS chat pool isolation / timeout without replay / bounded room retry / concurrent failures");
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "FAIL %s\n", e.what());
        return 1;
    }
}
