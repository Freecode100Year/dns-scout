#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>

// Picks the fastest trustworthy servers out of a country's public resolvers.
namespace Selector {

struct Candidate {
    QString ip;
    QString provider;
    // A well-known global resolver, used only when the country has too few.
    bool reserve = false;
};

struct Measured {
    Candidate candidate;
    double ms = -1;     // Median of the answered queries.
    double jitter = 0;  // Their standard deviation.
    double success = 0; // Answered share, 0 to 1.
};

struct Outcome {
    QList<Measured> ipv4; // The winners, fastest first: two, or fewer when fewer work.
    QList<Measured> ipv6; // Google's pair, always both, ms negative when unreachable.
    // The country's own that answered fastest, enough to choose from again.
    QList<Candidate> front;
    int tested = 0;
    int responding = 0;
    // The network answers DNS sent to an address where no server exists, so
    // every timing is of the network's own resolver.
    bool intercepted = false;
};

struct Reference {
    QByteArray name;
    QList<quint32> addresses;
};

struct Options {
    quint16 port = 53;
    // How long a query is waited for on a quick network, and at most on one
    // that is slow or busy with a download.
    int timeoutMs = 800;
    int slowestMs = 3000;
    // Servers whose replies tell how slow the network is right now.
    QStringList landmarks{"1.1.1.1", "8.8.8.8", "9.9.9.9", "208.67.222.222", "223.5.5.5", "119.29.29.29"};
    int concurrency = 96;
    int finalists = 16;
    int rounds = 4;
    QList<QByteArray> domains{"www.apple.com", "www.microsoft.com", "www.cloudflare.com"};
    // Names whose addresses are fixed and public, to catch forged answers.
    QList<Reference> references;
    // How many of them have to come back right.
    int referencesNeeded = 1;
    QString blackhole = "192.0.2.53";
};

QList<Candidate> reserves();
QList<Candidate> googleIpv6();
QList<Reference> publicReferences();
// The reliable public IPv4 resolvers in a list of public-dns.info's entries.
QList<Candidate> parseList(const QJsonArray &list, bool publicOnly = true);
// Adds a newer list to an older one. Nothing is dropped: an address in both
// takes its newer entry, and `added` counts those only the newer one has.
QJsonArray mergeLists(const QJsonArray &older, const QJsonArray &newer, int *added = nullptr);
bool faster(const Measured &a, const Measured &b);

Outcome run(const QList<Candidate> &country, const Options &options, const std::atomic_bool &cancel,
            const std::function<void(double)> &progress = {});

} // namespace Selector
