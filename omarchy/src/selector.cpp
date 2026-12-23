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

    // One query to everyone finds who answers from here, and roughly how fast.
    QList<DnsProbe::Question> sweep;
    for (const Candidate &c : all)
        sweep << DnsProbe::Question{c.ip, options.domains.first()};
    sweep << DnsProbe::Question{options.blackhole, options.domains.first()};
    const auto first = prober.ask(sweep, options.timeoutMs, options.concurrency, cancel,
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
    const auto repeated = prober.ask(again, options.timeoutMs, 24, cancel,
                                        [&](int done) { report(0.6 + 0.15 * done / again.size()); });
    for (qsizetype i = 0; i < repeated.size(); ++i)
        if (Measured &m = front[i % front.size()]; repeated[i].resolved())
            m.ms = qMin(m.ms, repeated[i].ms);
    std::sort(front.begin(), front.end(), faster);

    for (const Measured &m : front)
        outcome.front << m.candidate;

    // Reserves only take up time where the country's own might not do.
    QList<Measured> finalists = front.mid(0, options.finalists);
    if (finalists.size() < 8)
        finalists << spare;
    const qsizetype ipv4Count = finalists.size();
    for (const Candidate &c : googleIpv6())
        finalists << Measured{c};

    // Repeated queries, one server after another so none is asked twice at
    // once, and few in flight so they don't slow each other down.
    QList<DnsProbe::Question> timing;
    for (int round = 0; round < options.rounds; ++round)
        for (const QByteArray &domain : options.domains)
            for (const Measured &m : finalists)
                timing << DnsProbe::Question{m.candidate.ip, domain};
    const auto timed = prober.ask(timing, options.timeoutMs / 2, 8, cancel,
                                     [&](int done) { report(0.75 + 0.15 * done / timing.size()); });

    // A resolver that invents an address for a name nobody registered, or
    // forges the fixed ones, is out however fast it is.
    QByteArray unregistered = "dns-scout-";
    for (int i = 0; i < 20; ++i)
        unregistered += char('a' + QRandomGenerator::global()->bounded(26));
    unregistered += ".com";
    QList<DnsProbe::Question> trust;
    for (qsizetype i = 0; i < ipv4Count; ++i) {
        trust << DnsProbe::Question{finalists[i].candidate.ip, unregistered};
        for (const Reference &reference : options.references)
            trust << DnsProbe::Question{finalists[i].candidate.ip, reference.name};
    }
    const auto trusted = prober.ask(trust, options.timeoutMs * 2, 16, cancel,
                                       [&](int done) { report(0.9 + 0.1 * done / trust.size()); });
    if (cancel)
        return outcome;

    const int samples = options.rounds * int(options.domains.size());
    for (qsizetype i = 0; i < finalists.size(); ++i) {
        Measured &m = finalists[i];
        QList<double> times;
        for (int s = 0; s < samples; ++s)
            if (const auto &answer = timed[s * finalists.size() + i]; answer.resolved())
                times << answer.ms;
        m.success = double(times.size()) / samples;
        m.ms = -1;
        if (!times.isEmpty()) {
            std::sort(times.begin(), times.end());
            const qsizetype middle = times.size() / 2;
            m.ms = times.size() % 2 ? times[middle] : (times[middle - 1] + times[middle]) / 2;
            double mean = 0, variance = 0;
            for (double t : times)
                mean += t / times.size();
            for (double t : times)
                variance += (t - mean) * (t - mean) / times.size();
            m.jitter = std::sqrt(variance);
        }
        if (i >= ipv4Count) {
            outcome.ipv6 << m;
            continue;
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
        // Losing more than one query in twelve isn't good enough to live with.
        if (invented.ms >= 0 && invented.addresses.isEmpty() && right >= options.referencesNeeded && m.success >= 0.9)
            outcome.ipv4 << m;
    }
    std::sort(outcome.ipv4.begin(), outcome.ipv4.end(), faster);
    outcome.ipv4 = outcome.ipv4.mid(0, 2);
    // Reserves rank after the country's own whatever their speed; the pair
    // itself is ordered by speed alone.
    std::sort(outcome.ipv4.begin(), outcome.ipv4.end(), [](const Measured &a, const Measured &b) { return a.ms < b.ms; });
    report(1);
    return outcome;
}

} // namespace Selector
