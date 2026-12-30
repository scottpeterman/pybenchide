// tests/test_stopgen.cpp
//
// Which stop the session shows, when the adapter's events and answers come in
// an order a real debugpy produces only now and then. The session is pointed
// at a scripted fake adapter on a local QTcpServer, so each order is exact:
//
//  - an exception stop asks exceptionInfo, then stackTrace. Another thread's
//    stop that arrives between them is answered first, and the older stop's
//    frames, coming last, must not replace it.
//  - a continued that arrives before a stop's stackTrace is answered ends that
//    stop: the session must not then show a paused program that runs.
//  - a continued for another thread, without allThreadsContinued, leaves the
//    stop that is shown as it is.
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>

#include "dapclient.h"
#include "debugsession.h"
#include "testutil.h"

namespace {

struct Adapter {
    QTcpServer server;
    QTcpSocket *peer = nullptr;
    QByteArray buf;
    QVector<QJsonObject> received;
    int seq = 1;

    Adapter() {
        server.listen(QHostAddress::LocalHost, 0);
        QObject::connect(&server, &QTcpServer::newConnection, [this] {
            peer = server.nextPendingConnection();
            QObject::connect(peer, &QTcpSocket::readyRead, [this] {
                buf += peer->readAll();
                QByteArray body;
                QString err;
                while (DapClient::takeMessage(buf, &body, &err))
                    received.push_back(QJsonDocument::fromJson(body).object());
            });
        });
    }
    void send(const QJsonObject &o) {
        QJsonObject m = o;
        m.insert("seq", seq++);
        peer->write(DapClient::frame(m));
        peer->flush();
    }
    void event(const QString &name, const QJsonObject &body) {
        send(QJsonObject{{"type", "event"}, {"event", name}, {"body", body}});
    }
    void respond(const QJsonObject &request, const QJsonObject &body) {
        send(QJsonObject{{"type", "response"},
                         {"request_seq", request.value("seq")},
                         {"command", request.value("command")},
                         {"success", true},
                         {"body", body}});
    }
    // The requests named `command` so far, oldest first.
    QVector<QJsonObject> requests(const QString &command) const {
        QVector<QJsonObject> out;
        for (const QJsonObject &r : received)
            if (r.value("command").toString() == command) out.push_back(r);
        return out;
    }
    int count(const QString &command) const { return requests(command).size(); }
};

QJsonObject frames(const QString &name, int line) {
    return QJsonObject{
        {"stackFrames",
         QJsonArray{QJsonObject{{"id", line},
                                {"name", name},
                                {"line", line},
                                {"column", 1},
                                {"source", QJsonObject{{"path", "/tmp/stopgen.py"}}}}}},
        {"totalFrames", 1}};
}

int threadOf(const QJsonObject &request) {
    return request.value("arguments").toObject().value("threadId").toInt();
}

struct Fixture {
    Adapter adapter;
    DebugSession session;
    int stops = 0;
    QString lastFrameName;

    Fixture() {
        QObject::connect(&session, &DebugSession::stopped,
                         [this](const QString &, const QString &,
                                const QVector<DebugSession::StackFrame> &f) {
                             ++stops;
                             lastFrameName = f.isEmpty() ? QString() : f.first().name;
                         });
        session.client()->connectToAdapter("127.0.0.1", adapter.server.serverPort());
    }
    bool up() {
        return waitFor([&] { return session.client()->isConnected() && adapter.peer; }, 5000);
    }
};

}  // namespace

TEST(stopgen_an_older_exception_stop_does_not_replace_a_newer_stop) {
    Fixture f;
    CHECK(f.up());

    // Thread 1 stops on an exception: the session asks exceptionInfo first.
    f.adapter.event("stopped", QJsonObject{{"reason", "exception"},
                                           {"threadId", 1},
                                           {"description", "division by zero"}});
    CHECK(waitFor([&] { return f.adapter.count("exceptionInfo") == 1; }, 5000));

    // Thread 2 stops at a breakpoint before that is answered, and its
    // stackTrace is answered first.
    f.adapter.event("stopped", QJsonObject{{"reason", "breakpoint"}, {"threadId", 2}});
    CHECK(waitFor([&] { return f.adapter.count("stackTrace") == 1; }, 5000));
    CHECK_EQ(threadOf(f.adapter.requests("stackTrace").first()), 2);
    f.adapter.respond(f.adapter.requests("stackTrace").first(), frames("newer", 20));
    CHECK(waitFor([&] { return f.stops == 1; }, 5000));
    CHECK_EQ(f.lastFrameName.toStdString(), std::string("newer"));

    // Now thread 1's exceptionInfo comes in. Its stop is no longer the newest,
    // so it asks nothing more, and the shown stop stays thread 2's.
    f.adapter.respond(f.adapter.requests("exceptionInfo").first(),
                      QJsonObject{{"exceptionId", "ZeroDivisionError"},
                                  {"description", "division by zero"}});
    pump(300);
    CHECK_EQ(f.adapter.count("stackTrace"), 1);
    CHECK_EQ(f.stops, 1);
    CHECK_EQ(f.session.stoppedThread(), 2);
    CHECK(f.session.state() == DebugSession::State::Stopped);
    CHECK_EQ(f.session.lastFrames().first().name.toStdString(), std::string("newer"));
}

TEST(stopgen_a_late_stacktrace_for_an_older_stop_is_dropped) {
    Fixture f;
    CHECK(f.up());

    // Two breakpoint stops, both asking stackTrace, answered newest first.
    f.adapter.event("stopped", QJsonObject{{"reason", "breakpoint"}, {"threadId", 1}});
    CHECK(waitFor([&] { return f.adapter.count("stackTrace") == 1; }, 5000));
    f.adapter.event("stopped", QJsonObject{{"reason", "breakpoint"}, {"threadId", 2}});
    CHECK(waitFor([&] { return f.adapter.count("stackTrace") == 2; }, 5000));
    const QVector<QJsonObject> asked = f.adapter.requests("stackTrace");
    f.adapter.respond(asked[1], frames("newer", 20));
    CHECK(waitFor([&] { return f.stops == 1; }, 5000));
    f.adapter.respond(asked[0], frames("older", 10));
    pump(300);
    CHECK_EQ(f.stops, 1);
    CHECK_EQ(f.lastFrameName.toStdString(), std::string("newer"));
    CHECK_EQ(f.session.stoppedThread(), 2);
}

TEST(stopgen_a_continued_before_the_stacktrace_ends_that_stop) {
    Fixture f;
    CHECK(f.up());

    f.adapter.event("stopped", QJsonObject{{"reason", "breakpoint"}, {"threadId", 1}});
    CHECK(waitFor([&] { return f.adapter.count("stackTrace") == 1; }, 5000));
    // The thread goes on before its frames are in.
    f.adapter.event("continued", QJsonObject{{"threadId", 1}, {"allThreadsContinued", true}});
    pump(200);
    f.adapter.respond(f.adapter.requests("stackTrace").first(), frames("gone", 10));
    pump(300);
    CHECK_EQ(f.stops, 0);
    CHECK(f.session.state() != DebugSession::State::Stopped);
}

TEST(stopgen_another_threads_continued_leaves_the_stop) {
    Fixture f;
    CHECK(f.up());

    f.adapter.event("stopped", QJsonObject{{"reason", "breakpoint"}, {"threadId", 1}});
    CHECK(waitFor([&] { return f.adapter.count("stackTrace") == 1; }, 5000));
    f.adapter.respond(f.adapter.requests("stackTrace").first(), frames("here", 10));
    CHECK(waitFor([&] { return f.session.state() == DebugSession::State::Stopped; }, 5000));

    // Thread 2 alone goes on: the stop on thread 1 stays.
    f.adapter.event("continued", QJsonObject{{"threadId", 2}, {"allThreadsContinued", false}});
    pump(300);
    CHECK(f.session.state() == DebugSession::State::Stopped);
    CHECK_EQ(f.session.lastFrames().size(), 1);

    // Thread 1 going on, with no allThreadsContinued, ends it.
    f.adapter.event("continued", QJsonObject{{"threadId", 1}});
    CHECK(waitFor([&] { return f.session.state() == DebugSession::State::Running; }, 5000));

    // And so does every thread going on, whichever thread it names.
    f.adapter.event("stopped", QJsonObject{{"reason", "breakpoint"}, {"threadId", 1}});
    CHECK(waitFor([&] { return f.adapter.count("stackTrace") == 2; }, 5000));
    f.adapter.respond(f.adapter.requests("stackTrace").last(), frames("again", 12));
    CHECK(waitFor([&] { return f.session.state() == DebugSession::State::Stopped; }, 5000));
    f.adapter.event("continued", QJsonObject{{"threadId", 2}, {"allThreadsContinued", true}});
    CHECK(waitFor([&] { return f.session.state() == DebugSession::State::Running; }, 5000));
}
