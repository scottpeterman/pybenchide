// tests/test_jsonrpc.cpp
//
// JsonRpcProcess against tests/fixtures/rpc_peer.py, a peer that misbehaves on
// request. The real servers are test_language.cpp's and test_lint.cpp's; this
// is what they never do.
#include <QElapsedTimer>
#include <QJsonObject>

#include "debugsession.h"
#include "jsonrpcprocess.h"
#include "testutil.h"

namespace {

using State = JsonRpcProcess::State;

struct Peer : JsonRpcProcess {
    QJsonObject initResult;
    QJsonValue askedId;  // of a host/confirm, answered by the test
    QVector<QPair<QString, QJsonObject>> notes;

    Peer() {
        connect(this, &JsonRpcProcess::notificationReceived, this,
                [this](const QString &m, const QJsonObject &p) { notes.append({m, p}); });
    }
    void start(const QString &mode = QStringLiteral("normal")) {
        reset();
        launch(DebugSession::interpreterPath(testPython()),
               {QStringLiteral(PYBENCHIDE_FIXTURES "/rpc_peer.py"), mode}, QString(),
               QJsonObject{{"protocol", 1}});
    }
    bool startAndWait(const QString &mode = QStringLiteral("normal")) {
        start(mode);
        const bool ok = waitFor([this] { return state() == State::Ready; }, 30000);
        if (!ok) std::fprintf(stderr, "peer: %s\n", qUtf8Printable(lastError()));
        return ok;
    }
    void answer(const QJsonValue &result) { reply(askedId, result); }

protected:
    void onInitialized(const QJsonObject &result) override { initResult = result; }
    void onRequest(const QJsonValue &id, const QString &method,
                   const QJsonObject &params) override {
        if (method == "host/confirm") askedId = id;
        else JsonRpcProcess::onRequest(id, method, params);
    }
    // A plugin's name is its author's: a % in it must not be taken for ours.
    QString peerName() const override { return QStringLiteral("100%2 SQL"); }
};

}  // namespace

TEST(rpc_initialize_request_and_a_clean_stop) {
    Peer p;
    QString early;
    CHECK_EQ(p.request("echo", {}, [&](const QJsonValue &, const QJsonObject &e) {
        early = e.value("message").toString();
    }), 0);
    CHECK(early.contains("not ready"));
    if (!p.startAndWait()) { CHECK(false); return; }
    CHECK_EQ(p.initResult.value("echo").toObject().value("protocol").toInt(), 1);
    int got = 0;
    p.request("echo", {{"n", 7}}, [&](const QJsonValue &r, const QJsonObject &) {
        got = r.toObject().value("n").toInt();
    });
    CHECK(waitFor([&] { return got == 7; }, 10000));
    p.stop();
    CHECK(waitFor([&] { return p.state() == State::Stopped; }, 10000));
    CHECK(p.lastError().isEmpty());
}

TEST(rpc_cancel_reaches_the_peer_once) {
    Peer p;
    if (!p.startAndWait()) { CHECK(false); return; }
    int code = 0;
    const int id = p.request("wait", {}, [&](const QJsonValue &, const QJsonObject &e) {
        code = e.value("code").toInt();
    });
    p.cancel(id);
    CHECK(waitFor([&] { return code != 0; }, 10000));
    CHECK_EQ(code, -32800);
    p.cancel(id);    // answered already
    p.cancel(9999);  // never asked
    bool done = false;
    p.request("echo", {}, [&](const QJsonValue &, const QJsonObject &) { done = true; });
    CHECK(waitFor([&] { return done; }, 10000));
    CHECK(p.notes.isEmpty());
}

TEST(rpc_a_question_can_be_answered_later) {
    Peer p;
    if (!p.startAndWait()) { CHECK(false); return; }
    p.notify("ask", {{"method", "host/confirm"}});
    CHECK(waitFor([&] { return !p.askedId.isNull(); }, 10000));
    CHECK_EQ(p.askedId.toString().toStdString(), std::string("q1"));  // given back as it came
    p.answer(true);
    CHECK(waitFor([&] { return p.notes.size() == 1; }, 10000));
    if (p.notes.isEmpty()) return;
    CHECK(p.notes[0].second.value("result").toBool());

    p.notify("ask", {{"method", "host/nonsense"}});
    CHECK(waitFor([&] { return p.notes.size() == 2; }, 10000));
    if (p.notes.size() < 2) return;
    CHECK_EQ(p.notes[1].second.value("error").toObject().value("code").toInt(), -32601);

    // The dialog outlives the process: the answer goes nowhere, quietly.
    p.stop();
    CHECK(waitFor([&] { return p.state() == State::Stopped; }, 10000));
    p.answer(true);
}

TEST(rpc_a_peer_that_ends_by_itself_says_why) {
    Peer p;
    p.start("die-at-start");
    CHECK(waitFor([&] { return p.state() == State::Failed; }, 30000));
    CHECK_EQ(p.lastError().toStdString(), std::string("100%2 SQL exited (code 3)"));

    p.start("refuse");
    CHECK(waitFor([&] { return p.state() == State::Failed; }, 30000));
    CHECK_EQ(p.lastError().toStdString(), std::string("protocol 9 only"));

    if (!p.startAndWait()) { CHECK(false); return; }
    QString why;
    p.request("die-mid-message", {}, [&](const QJsonValue &, const QJsonObject &e) {
        why = e.value("message").toString();
    });
    CHECK(waitFor([&] { return p.state() == State::Failed; }, 10000));
    CHECK_EQ(why.toStdString(), std::string("100%2 SQL exited (code 4)"));

    // The half message must not be the start of the next run's first one.
    CHECK(p.startAndWait());
}

TEST(rpc_a_deaf_peer_is_killed_and_an_old_stop_spares_the_new_one) {
    Peer p;
    if (!p.startAndWait("deaf")) { CHECK(false); return; }
    QElapsedTimer t;
    t.start();
    p.stop();
    CHECK(waitFor([&] { return p.state() == State::Stopped; }, 10000));
    // Two seconds, less the 5% Qt's timers may be early, and some to spare.
    CHECK(t.elapsed() >= 1500);

    // Stopped, restarted, and stopped again 1.2 s later: the first stop's
    // kill, due 0.8 s after that, belongs to a process that is gone.
    if (!p.startAndWait("deaf")) { CHECK(false); return; }
    p.stop();
    QElapsedTimer sinceFirst;
    sinceFirst.start();
    p.start("deaf");
    waitFor([&] { return p.state() == State::Ready && sinceFirst.elapsed() >= 1200; }, 30000);
    t.start();
    p.stop();
    CHECK(waitFor([&] { return p.state() == State::Stopped; }, 10000));
    CHECK(t.elapsed() >= 1500);
}

TEST(rpc_a_flood_arrives_whole_and_in_order) {
    Peer p;
    if (!p.startAndWait()) { CHECK(false); return; }
    const int count = 20000;
    int result = 0;
    p.request("flood", {{"count", count}}, [&](const QJsonValue &r, const QJsonObject &) {
        result = r.toInt();
    });
    CHECK(waitFor([&] { return result == count; }, 60000));
    CHECK_EQ(static_cast<int>(p.notes.size()), count);
    bool ordered = true;
    for (int i = 0; i < p.notes.size(); ++i)
        ordered = ordered && p.notes[i].second.value("i").toInt() == i;
    CHECK(ordered);
}
