#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

#include <atomic>
#include <functional>

// Plain DNS over UDP, timed on this machine. It blocks, so it runs on a worker
// thread, where nothing the window draws gets into the measurements.
namespace DnsProbe {

struct Question {
    QString server;
    QByteArray name;
};

struct Answer {
    double ms = -1; // Negative when nothing valid came back in time.
    int rcode = -1;
    QList<quint32> addresses;

    bool resolved() const { return ms >= 0 && rcode == 0 && !addresses.isEmpty(); }
};

QByteArray buildQuery(quint16 id, const QByteArray &name);
// False when the packet isn't a complete reply to exactly this query.
bool parseReply(const QByteArray &packet, const QByteArray &query, Answer *answer);

// Sends everything from one socket per address family. A router keeps an entry
// for each pair of port and server it sees, and a socket per query would fill
// its table and stall the whole network, so a run shares one Prober.
class Prober {
public:
    explicit Prober(quint16 port = 53);
    ~Prober();
    Prober(const Prober &) = delete;
    Prober &operator=(const Prober &) = delete;

    // Asks every question for A records, at most `concurrency` at a time, and
    // returns the answers in the same order. `progress` gets the number finished.
    QList<Answer> ask(const QList<Question> &questions, int timeoutMs, int concurrency, const std::atomic_bool &cancel,
                      const std::function<void(int)> &progress = {});

private:
    quint16 m_port;
    int m_ipv4;
    int m_ipv6;
};

} // namespace DnsProbe
