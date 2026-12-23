#pragma once

#include "selector.h"

#include <QEventLoopLocker>
#include <QHash>
#include <QNetworkAccessManager>
#include <QObject>
#include <QProcess>
#include <QStringList>
#include <QThread>
#include <QUrl>
#include <QVariantList>

#include <memory>

// One run, start to finish: find the country, update its public DNS servers, time
// them here, and hand the winners to the privileged helper. Texts are left to
// QML, which gets a stage and an error to put into words.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(Stage stage READ stage NOTIFY changed)
    Q_PROPERTY(Error error READ error NOTIFY changed)
    Q_PROPERTY(QString errorDetail READ errorDetail NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString countryCode READ countryCode NOTIFY changed)
    Q_PROPERTY(QString address READ address NOTIFY changed)
    Q_PROPERTY(QVariantList ipv4 READ ipv4 NOTIFY changed)
    Q_PROPERTY(QVariantList ipv6 READ ipv6 NOTIFY changed)
    Q_PROPERTY(int tested READ tested NOTIFY changed)
    Q_PROPERTY(int responding READ responding NOTIFY changed)
    Q_PROPERTY(bool intercepted READ intercepted NOTIFY changed)
    Q_PROPERTY(int added READ added NOTIFY changed)
    Q_PROPERTY(bool listMissing READ listMissing NOTIFY changed)
    Q_PROPERTY(bool restorable READ restorable NOTIFY changed)

public:
    enum Stage { Idle, Locating, Listing, Testing, Applying, Applied, Restoring, Restored, Failed };
    Q_ENUM(Stage)
    enum Error { NoError, NoCountry, NoServers, NotAuthorized, ApplyFailed };
    Q_ENUM(Error)

    struct Config {
        // Services that say which country a request came from, tried in order.
        QList<QUrl> locators{QUrl("https://www.cloudflare.com/cdn-cgi/trace"), QUrl("https://api.country.is/"),
                             QUrl("https://ipwho.is/")};
        // %1 is the country code in lowercase.
        QString list = "https://public-dns.info/nameserver/%1.json";
        // Every country's servers as of the release: {"US": [entry, ...], ...}.
        QString bundled = ":/nameservers.json";
        // Where a country's own updates are kept between runs.
        QString dataDirectory;
        // The helper with whatever gets it root; empty works that out itself.
        QStringList helper;
        QString appliedFile = "/etc/systemd/resolved.conf.d/90-dns-scout.conf";
        bool publicOnly = true;
        Selector::Options options;
    };

    explicit Backend(const Config &config, QObject *parent = nullptr);
    ~Backend() override;

    Stage stage() const { return m_stage; }
    Error error() const { return m_error; }
    QString errorDetail() const { return m_errorDetail; }
    bool busy() const;
    double progress() const { return m_progress; }
    QString countryCode() const { return m_countryCode; }
    QString address() const { return m_address; }
    QVariantList ipv4() const { return m_ipv4; }
    QVariantList ipv6() const { return m_ipv6; }
    int tested() const { return m_tested; }
    int responding() const { return m_responding; }
    bool intercepted() const { return m_intercepted; }
    int added() const { return m_added; }
    bool listMissing() const { return m_listMissing; }
    bool restorable() const;

    Q_INVOKABLE void optimize();
    Q_INVOKABLE void restore();
    // Takes the language so a binding asks again when it changes.
    Q_INVOKABLE QString countryName(const QString &code, const QString &language) const;

    // Made-up results, for looking at the window without touching the network.
    void showSample(const QString &stage);

    // The country code and address in a locator's answer; empty when neither
    // Cloudflare's key=value lines nor JSON.
    static QPair<QString, QString> parseLocation(const QByteArray &answer);

signals:
    void changed();
    void progressChanged();

private:
    void setStage(Stage stage);
    void fail(Error error, const QString &detail = {});
    void locate(int attempt);
    void fetchList();
    void test(const QList<Selector::Candidate> &candidates);
    void finishTest(const Selector::Outcome &outcome);
    void runHelper(const QStringList &arguments, Stage success);
    void startHelper(const QStringList &command, const QStringList &arguments, Stage success);

    Config m_config;
    QNetworkAccessManager m_network;
    Stage m_stage = Idle;
    Error m_error = NoError;
    QString m_errorDetail;
    double m_progress = 0;
    QString m_countryCode;
    QString m_address;
    QVariantList m_ipv4;
    QVariantList m_ipv6;
    int m_tested = 0;
    int m_responding = 0;
    bool m_intercepted = false;
    int m_added = 0; // Addresses the last update brought that weren't known.
    bool m_listMissing = false;
    bool m_sample = false;
    // The best of the last full test, and the address it was made from. From
    // the same address only these are timed again: hundreds of servers each
    // time is a load the network shouldn't carry twice.
    QList<Selector::Candidate> m_front;
    QString m_frontAddress;
    std::atomic_bool m_cancel{false};
    std::unique_ptr<QThread> m_worker;
    // Closing the window while DNS is being changed waits for it to finish.
    std::unique_ptr<QEventLoopLocker> m_locker;
    QHash<QString, QHash<QString, QString>> m_countryNames;
};
