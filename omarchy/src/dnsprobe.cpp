#include "dnsprobe.h"

#include <QRandomGenerator>
#include <QtEndian>

#include <algorithm>
#include <arpa/inet.h>
#include <chrono>
#include <cstring>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

double millisecondsSince(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// Where a query goes and its answer has to come from.
struct Endpoint {
    sockaddr_storage address{};
    socklen_t size = 0;

    Endpoint() = default;
    Endpoint(const QString &server, quint16 port) {
        const QByteArray text = server.toLatin1();
        auto *v4 = reinterpret_cast<sockaddr_in *>(&address);
        auto *v6 = reinterpret_cast<sockaddr_in6 *>(&address);
        if (inet_pton(AF_INET, text.constData(), &v4->sin_addr) == 1) {
            v4->sin_family = AF_INET;
            v4->sin_port = htons(port);
            size = sizeof *v4;
        } else {
            address = {};
            if (inet_pton(AF_INET6, text.constData(), &v6->sin6_addr) != 1)
                return;
            v6->sin6_family = AF_INET6;
            v6->sin6_port = htons(port);
            size = sizeof *v6;
        }
    }

    bool isIpv4() const { return address.ss_family == AF_INET; }
    bool operator==(const Endpoint &other) const {
        if (address.ss_family != other.address.ss_family)
            return false;
        if (isIpv4()) {
            const auto *a = reinterpret_cast<const sockaddr_in *>(&address);
            const auto *b = reinterpret_cast<const sockaddr_in *>(&other.address);
            return a->sin_port == b->sin_port && a->sin_addr.s_addr == b->sin_addr.s_addr;
        }
        const auto *a = reinterpret_cast<const sockaddr_in6 *>(&address);
        const auto *b = reinterpret_cast<const sockaddr_in6 *>(&other.address);
        return a->sin6_port == b->sin6_port && memcmp(&a->sin6_addr, &b->sin6_addr, sizeof a->sin6_addr) == 0;
    }
};

// Moves past a name, compressed or not; false when it runs off the packet.
bool skipName(const QByteArray &packet, qsizetype *at) {
    while (*at < packet.size()) {
        const uchar length = uchar(packet[*at]);
        if ((length & 0xc0) == 0xc0) {
            *at += 2;
            return *at <= packet.size();
        }
        if (length & 0xc0)
            return false;
        *at += 1 + length;
        if (length == 0)
            return *at <= packet.size();
    }
    return false;
}

quint16 read16(const QByteArray &packet, qsizetype at) {
    return quint16(uchar(packet.at(at)) << 8 | uchar(packet.at(at + 1)));
}

} // namespace

namespace DnsProbe {

QByteArray buildQuery(quint16 id, const QByteArray &name) {
    QByteArray query(12, '\0');
    qToBigEndian(id, query.data());
    query[2] = 1; // Recursion desired.
    query[5] = 1; // One question.
    for (const QByteArray &label : name.split('.')) {
        query += char(label.size());
        query += label;
    }
    query += QByteArray::fromHex("0000010001"); // Root label, type A, class IN.
    return query;
}

bool parseReply(const QByteArray &packet, const QByteArray &query, Answer *answer) {
    // The same id, a response that isn't truncated, and the question echoed.
    if (packet.size() < query.size() || packet.left(2) != query.left(2) || !(packet[2] & 0x80) || (packet[2] & 0x02)
        || read16(packet, 4) != 1
        || packet.mid(12, query.size() - 12).toLower() != query.mid(12).toLower())
        return false;

    QList<quint32> addresses;
    qsizetype at = query.size();
    for (int left = read16(packet, 6); left > 0; --left) {
        if (!skipName(packet, &at) || at + 10 > packet.size())
            return false;
        const quint16 type = read16(packet, at);
        const quint16 length = read16(packet, at + 8);
        at += 10;
        if (at + length > packet.size())
            return false;
        if (type == 1 && length == 4)
            addresses << qFromBigEndian<quint32>(packet.constData() + at);
        at += length;
    }
    answer->rcode = packet[3] & 0x0f;
    answer->addresses = addresses;
    return true;
}

Prober::Prober(quint16 port)
    : m_port(port), m_ipv4(socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)),
      m_ipv6(socket(AF_INET6, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)) {}

Prober::~Prober() {
    for (int fd : {m_ipv4, m_ipv6})
        if (fd >= 0)
            close(fd);
}

QList<Answer> Prober::ask(const QList<Question> &questions, int timeoutMs, int concurrency,
                          const std::atomic_bool &cancel, const std::function<void(int)> &progress) {
    struct Pending {
        qsizetype index;
        Endpoint to;
        QByteArray query;
        Clock::time_point sent;
    };
    QList<Answer> answers(questions.size());
    std::vector<Pending> pending;
    qsizetype next = 0;
    int finished = 0;

    auto receive = [&](int fd) {
        QByteArray packet(4096, Qt::Uninitialized);
        for (;;) {
            Endpoint from;
            from.size = sizeof from.address;
            const ssize_t size = recvfrom(fd, packet.data(), size_t(packet.size()), 0,
                                          reinterpret_cast<sockaddr *>(&from.address), &from.size);
            if (size < 0)
                return;
            const QByteArray received = packet.left(size);
            for (auto p = pending.begin(); p != pending.end(); ++p) {
                Answer answer;
                if (!(p->to == from) || !parseReply(received, p->query, &answer))
                    continue;
                answer.ms = millisecondsSince(p->sent);
                answers[p->index] = answer;
                pending.erase(p);
                ++finished;
                break;
            }
        }
    };

    while (!cancel && (next < questions.size() || !pending.empty())) {
        while (next < questions.size() && int(pending.size()) < concurrency) {
            const qsizetype index = next++;
            const Endpoint to(questions[index].server, m_port);
            const QByteArray query = buildQuery(quint16(QRandomGenerator::global()->bounded(65536)), questions[index].name);
            const auto sent = Clock::now();
            if (to.size == 0
                || sendto(to.isIpv4() ? m_ipv4 : m_ipv6, query.constData(), size_t(query.size()), 0,
                          reinterpret_cast<const sockaddr *>(&to.address), to.size) != query.size()) {
                ++finished; // No address, or no route to it.
                continue;
            }
            pending.push_back({index, to, query, sent});
        }

        // Wakes for a reply, the oldest query's deadline, or a cancel.
        int wait = 100;
        for (const Pending &p : pending)
            wait = qBound(0, int(timeoutMs - millisecondsSince(p.sent)) + 1, wait);
        pollfd sockets[] = {{m_ipv4, POLLIN, 0}, {m_ipv6, POLLIN, 0}};
        if (!pending.empty() && poll(sockets, 2, wait) > 0)
            for (const pollfd &s : sockets)
                if (s.revents)
                    receive(s.fd);

        const auto late = std::remove_if(pending.begin(), pending.end(),
                                         [&](const Pending &p) { return millisecondsSince(p.sent) >= timeoutMs; });
        finished += int(pending.end() - late);
        pending.erase(late, pending.end());
        if (progress)
            progress(finished);
    }
    return answers;
}

} // namespace DnsProbe
