#include "selector.h"

#include "dnsprobe.h"

#include <QHostAddress>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace {

quint32 address(const char *text) {
    return QHostAddress(QString::fromLatin1(text)).toIPv4Address();
}

double median(QList<double> values) {
    std::sort(values.begin(), values.end());
    const qsizetype middle = values.size() / 2;
    return values.size() % 2 ? values[middle] : (values[middle - 1] + values[middle]) / 2;
}

} // namespace

namespace Selector {

QList<Candidate> reserves() {
    return {{"1.1.1.1", "Cloudflare", true},      {"8.8.8.8", "Google", true},    {"9.9.9.9", "Quad9", true},
            {"208.67.222.222", "OpenDNS", true}, {"223.5.5.5", "AliDNS", true}, {"119.29.29.29", "DNSPod", true}};
}

QList<Candidate> googleIpv6() {
    return {{"2001:4860:4860::8888", "Google"}, {"2001:4860:4860::8844", "Google"}};
}

QList<Reference> publicReferences() {
    return {{"one.one.one.one", {address("1.1.1.1"), address("1.0.0.1")}},
            {"dns.alidns.com", {address("223.5.5.5"), address("223.6.6.6")}},
            {"dns.quad9.net", {address("9.9.9.9"), address("149.112.112.112")}}};
}

QJsonArray mergeLists(const QJsonArray &older, const QJsonArray &newer, int *added) {
    QJsonArray merged = older;
    QHash<QString, qsizetype> places;
    for (qsizetype i = 0; i < merged.size(); ++i)
        places.insert(QHostAddress(merged[i].toObject().value("ip").toString()).toString(), i);
    int count = 0;
    for (const QJsonValue &entry : newer) {
        const QHostAddress ip(entry.toObject().value("ip").toString());
        if (ip.isNull())
            continue;
        if (const auto place = places.constFind(ip.toString()); place != places.constEnd()) {
            merged[*place] = entry;
        } else {
            places.insert(ip.toString(), merged.size());
            merged.append(entry);
            ++count;
        }
    }
    if (added)
        *added = count;
    return merged;
}

QList<Candidate> parseList(const QJsonArray &list, bool publicOnly) {
    QList<Candidate> found;
    QSet<QString> seen;
    for (const QJsonValue &value : list) {
        const QJsonObject entry = value.toObject();
        const QHostAddress ip(entry.value("ip").toString());
        if (ip.protocol() != QAbstractSocket::IPv4Protocol || (publicOnly && (!ip.isGlobal() || ip.isPrivateUse()))
            || entry.value("reliability").toDouble() < 0.9 || !entry.value("error").toString().isEmpty()
            || seen.contains(ip.toString()))
            continue;
        seen << ip.toString();
        QString provider = entry.value("as_org").toString().simplified();
        if (provider.isEmpty())
            provider = entry.value("name").toString();
        found << Candidate{ip.toString(), provider.left(80)};
    }
    return found;
}

bool faster(const Measured &a, const Measured &b) {
    if (a.candidate.reserve != b.candidate.reserve)
        return !a.candidate.reserve;
    if (a.ms != b.ms)
        return a.ms < b.ms;
    return a.jitter < b.jitter;
}

Outcome run(const QList<Candidate> &country, const Options &options, const std::atomic_bool &cancel,
            const std::function<void(double)> &progress) {
    auto report = [&](double value) {
        if (progress)
            progress(value);
    };
    Outcome outcome;
    DnsProbe::Prober prober(options.port);

    QList<Candidate> all = country;
    QSet<QString> listed;
    for (const Candidate &c : country)
        listed << c.ip;
    for (const Candidate &c : reserves())
        if (!listed.contains(c.ip))
            all << c;

    // A download elsewhere on the connection can hold every reply back by a
    // second. That says nothing about the servers, so the wait follows the
    // network. The factor leaves room for the load the sweep itself adds.
    QList<DnsProbe::Question> gauge;
    for (int round = 0; round < 2; ++round)
        for (const QString &ip : options.landmarks)
            gauge << DnsProbe::Question{ip, options.domains.first()};
    QList<double> delays;
    for (const DnsProbe::Answer &answer : prober.ask(gauge, options.slowestMs, 6, cancel))
        if (answer.ms >= 0)
            delays << answer.ms;
    int patience = options.timeoutMs;
    if (!delays.isEmpty())
        patience = qBound(options.timeoutMs, int(8 * median(delays)), qMax(options.timeoutMs, options.slowestMs));

    // One query to everyone finds who answers from here, and roughly how fast.
    QList<DnsProbe::Question> sweep;
    for (const Candidate &c : all)
        sweep << DnsProbe::Question{c.ip, options.domains.first()};
    sweep << DnsProbe::Question{options.blackhole, options.domains.first()};
    const auto first = prober.ask(sweep, patience, options.concurrency, cancel,
                                     [&](int done) { report(0.6 * done / sweep.size()); });
    if (cancel)
        return outcome;
    outcome.tested = int(all.size());
    outcome.intercepted = first.last().ms >= 0;

    QList<Measured> answering;
    for (qsizetype i = 0; i < all.size(); ++i)
        if (first[i].resolved())
            answering << Measured{all[i], first[i].ms, 0, 1};
    outcome.responding = int(answering.size());
    std::sort(answering.begin(), answering.end(), faster);

    // One reply says little on a busy Wi-Fi, so the front of the field is asked
    // again, and each keeps its best time: delays only ever add to a reply.
    QList<Measured> front;
    QList<Measured> spare;
    for (const Measured &m : answering) {
        if (m.candidate.reserve)
            spare << m;
        else if (front.size() < options.finalists * 5)
            front << m;
    }
    QList<DnsProbe::Question> again;
    for (int round = 0; round < 3; ++round)
        for (const Measured &m : front)
            again << DnsProbe::Question{m.candidate.ip, options.domains.first()};
    const auto repeated = prober.ask(again, patience, 24, cancel,
                                        [&](int done) { report(0.6 + 0.15 * done / again.size()); });
    for (qsizetype i = 0; i < repeated.size(); ++i)
        if (Measured &m = front[i % front.size()]; repeated[i].resolved())
            m.ms = qMin(m.ms, repeated[i].ms);
    std::sort(front.begin(), front.end(), faster);

    for (const Measured &m : front)
        outcome.front << m.candidate;

    // A resolver that invents an address for a name nobody registered, or
    // forges the fixed ones, is out however fast it is.
    QByteArray unregistered = "dns-scout-";
    for (int i = 0; i < 20; ++i)
        unregistered += char('a' + QRandomGenerator::global()->bounded(26));
    unregistered += ".com";

    // Times the servers and returns, for each, whether its answers are honest.
    const int samples = options.rounds * int(options.domains.size());
    auto judge = [&](QList<Measured> &servers, double from, double to) {
        // One server after another so none is asked twice at once, and few in
        // flight so they don't slow each other down.
        QList<DnsProbe::Question> timing;
        for (int round = 0; round < options.rounds; ++round)
            for (const QByteArray &domain : options.domains)
                for (const Measured &m : servers)
                    timing << DnsProbe::Question{m.candidate.ip, domain};
        const double turn = from + (to - from) * 0.6;
        const auto timed = prober.ask(timing, patience, 8, cancel,
                                      [&](int done) { report(from + (turn - from) * done / timing.size()); });

        QList<DnsProbe::Question> trust;
        for (const Measured &m : servers) {
            trust << DnsProbe::Question{m.candidate.ip, unregistered};
            for (const Reference &reference : options.references)
                trust << DnsProbe::Question{m.candidate.ip, reference.name};
        }
        auto trusted = prober.ask(trust, qMax(patience, options.timeoutMs * 2), 16, cancel,
                                        [&](int done) { report(turn + (to - turn) * done / trust.size()); });

        // A lost packet isn't a lie, so what went unanswered is asked once more.
        QList<DnsProbe::Question> unanswered;
        QList<qsizetype> places;
        for (qsizetype i = 0; i < trust.size(); ++i) {
            if (trusted[i].ms < 0) {
                unanswered << trust[i];
                places << i;
            }
        }
        const auto second = prober.ask(unanswered, qMax(patience, options.timeoutMs * 2), 16, cancel);
        for (qsizetype i = 0; i < second.size(); ++i)
            trusted[places[i]] = second[i];

        QList<bool> honest;
        for (qsizetype i = 0; i < servers.size(); ++i) {
            Measured &m = servers[i];
            QList<double> times;
            for (int s = 0; s < samples; ++s)
                if (const auto &answer = timed[s * servers.size() + i]; answer.resolved())
                    times << answer.ms;
            m.success = double(times.size()) / samples;
            m.ms = -1;
            if (!times.isEmpty()) {
                m.ms = median(times);
                double mean = 0, variance = 0;
                for (double t : times)
                    mean += t / times.size();
                for (double t : times)
                    variance += (t - mean) * (t - mean) / times.size();
                m.jitter = std::sqrt(variance);
            }

            const qsizetype offset = i * (options.references.size() + 1);
            const DnsProbe::Answer &invented = trusted[offset];
            int right = 0;
            for (qsizetype r = 0; r < options.references.size(); ++r) {
                const DnsProbe::Answer &answer = trusted[offset + 1 + r];
                const QList<quint32> &known = options.references[r].addresses;
                if (answer.resolved()
                    && std::all_of(answer.addresses.begin(), answer.addresses.end(),
                                   [&](quint32 a) { return known.contains(a); }))
                    ++right;
            }
            honest << (invented.ms >= 0 && invented.addresses.isEmpty() && right >= options.referencesNeeded);
        }
        return honest;
    };

    QList<Measured> judged;
    double best = 0; // The best share answered: what this network lets through.
    auto pick = [&](QList<Measured> servers, double from, double to) {
        const QList<bool> honest = judge(servers, from, to);
        for (qsizetype i = 0; i < servers.size(); ++i) {
            best = qMax(best, servers[i].success);
            if (honest[i])
                judged << servers[i];
        }
        // Losing more than one query in twelve isn't good enough to live with,
        // unless the network loses them whoever is asked.
        const double enough = qMax(0.5, qMin(0.9, best - 0.1));
        outcome.ipv4.clear();
        for (const Measured &m : judged)
            if (m.success >= enough)
                outcome.ipv4 << m;
    };

    for (const Candidate &c : googleIpv6())
        outcome.ipv6 << Measured{c};
    judge(outcome.ipv6, 0.75, 0.78);

    // Reserves only take up time where the country's own might not do.
    QList<Measured> finalists = front.mid(0, options.finalists);
    const bool few = finalists.size() < 8;
    if (few)
        finalists << spare;
    pick(finalists, 0.78, 0.92);
    if (outcome.ipv4.size() < 2 && !cancel) {
        QList<Measured> others = front.mid(options.finalists, options.finalists);
        if (!few)
            others << spare;
        if (!others.isEmpty())
            pick(others, 0.92, 1);
    }
    if (cancel)
        return outcome;

    std::sort(outcome.ipv4.begin(), outcome.ipv4.end(), faster);
    outcome.ipv4 = outcome.ipv4.mid(0, 2);
    // Reserves rank after the country's own whatever their speed; the pair
    // itself is ordered by speed alone.
    std::sort(outcome.ipv4.begin(), outcome.ipv4.end(), [](const Measured &a, const Measured &b) { return a.ms < b.ms; });
    report(1);
    return outcome;
}

} // namespace Selector
