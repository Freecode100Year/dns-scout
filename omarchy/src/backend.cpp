#include "backend.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtQml>

namespace {

constexpr qint64 largestList = 8 * 1024 * 1024;

QVariantMap row(const Selector::Measured &m) {
    return {{"ip", m.candidate.ip}, {"provider", m.candidate.provider}, {"ms", m.ms}};
}

QNetworkRequest request(const QUrl &url, int timeoutMs) {
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, "dns-scout/" + QCoreApplication::applicationVersion());
    request.setTransferTimeout(timeoutMs);
    return request;
}

QJsonDocument readJson(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()) : QJsonDocument();
}

} // namespace

Backend::Backend(const Config &config, QObject *parent) : QObject(parent), m_config(config) {
    // Gives QML the names of the stages and errors; the object itself is still
    // handed over as a context property.
    qmlRegisterUncreatableType<Backend>("DnsScout", 1, 0, "Backend", "made in main()");
    if (m_config.dataDirectory.isEmpty())
        m_config.dataDirectory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (m_config.options.references.isEmpty())
        m_config.options.references = Selector::publicReferences();

    QFile file(":/countries.json");
    if (file.open(QIODevice::ReadOnly)) {
        const QJsonObject languages = QJsonDocument::fromJson(file.readAll()).object();
        for (auto language = languages.begin(); language != languages.end(); ++language) {
            const QJsonObject names = language.value().toObject();
            for (auto name = names.begin(); name != names.end(); ++name)
                m_countryNames[language.key()][name.key()] = name.value().toString();
        }
    }
}

Backend::~Backend() {
    m_cancel = true;
    if (m_worker)
        m_worker->wait();
}

bool Backend::busy() const {
    return m_stage == Locating || m_stage == Listing || m_stage == Testing || m_stage == Applying
        || m_stage == Restoring;
}

bool Backend::restorable() const {
    return m_sample || QFile::exists(m_config.appliedFile);
}

QString Backend::countryName(const QString &code, const QString &language) const {
    const QString name = m_countryNames.value(language).value(code);
    return name.isEmpty() ? m_countryNames.value("en").value(code, code) : name;
}

void Backend::setStage(Stage stage) {
    m_stage = stage;
    if (stage != Failed) {
        m_error = NoError;
        m_errorDetail.clear();
    }
    emit changed();
}

void Backend::fail(Error error, const QString &detail) {
    m_error = error;
    m_errorDetail = detail;
    setStage(Failed);
}

void Backend::optimize() {
    if (busy() || m_sample)
        return;
    m_ipv4.clear();
    m_ipv6.clear();
    m_tested = m_responding = m_added = 0;
    m_intercepted = m_listMissing = false;
    m_progress = 0;
    emit progressChanged();
    setStage(Locating);
    locate(0);
}

QPair<QString, QString> Backend::parseLocation(const QByteArray &answer) {
    QString code, address;
    const QJsonObject json = QJsonDocument::fromJson(answer).object();
    if (!json.isEmpty()) {
        code = json.value(json.contains("country_code") ? "country_code" : "country").toString();
        address = json.value("ip").toString();
    } else {
        for (const QByteArray &line : answer.split('\n')) {
            if (line.startsWith("loc="))
                code = QString::fromLatin1(line.mid(4).trimmed());
            else if (line.startsWith("ip="))
                address = QString::fromLatin1(line.mid(3).trimmed());
        }
    }
    // XX is Cloudflare's "unknown" and T1 its Tor; neither is a country. The
    // code also ends up in a URL and a file name, so it has to be two letters.
    static const QRegularExpression country("^[A-Z]{2}$");
    if (!country.match(code).hasMatch() || code == "XX")
        return {};
    return {code, QHostAddress(address).isNull() ? QString() : address};
}

void Backend::locate(int attempt) {
    if (attempt >= m_config.locators.size()) {
        fail(NoCountry);
        return;
    }
    QNetworkReply *reply = m_network.get(request(m_config.locators[attempt], 6000));
    connect(reply, &QNetworkReply::finished, this, [this, reply, attempt] {
        reply->deleteLater();
        const auto [code, address] =
            reply->error() == QNetworkReply::NoError ? parseLocation(reply->read(65536)) : QPair<QString, QString>();
        if (code.isEmpty()) {
            locate(attempt + 1);
            return;
        }
        m_countryCode = code;
        m_address = address;
        if (!address.isEmpty() && address == m_frontAddress && m_front.size() >= m_config.options.finalists) {
            test(m_front);
            return;
        }
        m_front.clear();
        setStage(Listing);
        fetchList();
    });
}

// Only this country's list is asked for; every other country's stays as the
// release has it.
void Backend::fetchList() {
    QNetworkReply *reply = m_network.get(request(QUrl(m_config.list.arg(m_countryCode.toLower())), 12000));
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received) {
        if (received > largestList)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        const QString path = m_config.dataDirectory + "/" + m_countryCode.toLower() + ".json";
        QJsonArray saved = readJson(path).array();
        QJsonArray known = Selector::mergeLists(readJson(m_config.bundled).object().value(m_countryCode).toArray(), saved);
        if (reply->error() == QNetworkReply::NoError) {
            const QJsonArray update = QJsonDocument::fromJson(reply->readAll()).array();
            known = Selector::mergeLists(known, update, &m_added);
            saved = Selector::mergeLists(saved, update);
            if (!update.isEmpty() && QDir().mkpath(m_config.dataDirectory)) {
                const QByteArray json = QJsonDocument(saved).toJson(QJsonDocument::Compact);
                QSaveFile file(path);
                file.setDirectWriteFallback(false);
                if (file.open(QIODevice::WriteOnly) && file.write(json) == json.size())
                    file.commit();
            }
        }
        const QList<Selector::Candidate> candidates = Selector::parseList(known, m_config.publicOnly);
        m_listMissing = candidates.isEmpty();
        test(candidates);
    });
}

void Backend::test(const QList<Selector::Candidate> &candidates) {
    setStage(Testing);
    if (m_worker)
        m_worker->wait();
    m_worker.reset(QThread::create([this, candidates, options = m_config.options] {
        double reported = 0;
        const Selector::Outcome outcome = Selector::run(candidates, options, m_cancel, [&](double value) {
            // Whole percents are all the bar can show.
            if (value - reported < 0.01 && value < 1)
                return;
            reported = value;
            QMetaObject::invokeMethod(this, [this, value] {
                m_progress = value;
                emit progressChanged();
            });
        });
        if (!m_cancel)
            QMetaObject::invokeMethod(this, [this, outcome] { finishTest(outcome); });
    }));
    m_worker->start();
}

void Backend::finishTest(const Selector::Outcome &outcome) {
    m_tested = outcome.tested;
    m_responding = outcome.responding;
    m_intercepted = outcome.intercepted;
    m_front = outcome.front;
    m_frontAddress = m_address;
    QStringList servers;
    for (const Selector::Measured &m : outcome.ipv4) {
        m_ipv4 << row(m);
        servers << m.candidate.ip;
    }
    for (const Selector::Measured &m : outcome.ipv6) {
        m_ipv6 << row(m);
        servers << m.candidate.ip;
    }
    if (outcome.ipv4.size() < 2) {
        m_front.clear(); // Next time starts over.
        fail(NoServers);
        return;
    }
    runHelper(QStringList{"apply"} + servers, Applied);
}

void Backend::restore() {
    if (busy() || m_sample || !restorable())
        return;
    runHelper({"restore"}, Restored);
}

void Backend::runHelper(const QStringList &arguments, Stage success) {
    m_locker = std::make_unique<QEventLoopLocker>();
    setStage(success == Applied ? Applying : Restoring);
    if (!m_config.helper.isEmpty()) {
        startHelper(m_config.helper, arguments, success);
        return;
    }
    // Where sudo runs the helper without a password nothing needs to be asked;
    // everywhere else polkit puts its prompt on screen.
    auto *sudo = new QProcess(this);
    auto choose = [this, sudo, arguments, success](bool passwordless) {
        sudo->disconnect(this);
        sudo->deleteLater();
        startHelper(passwordless ? QStringList{"sudo", "-n", HELPER_PATH} : QStringList{"pkexec", HELPER_PATH},
                    arguments, success);
    };
    connect(sudo, &QProcess::finished, this, [choose](int code, QProcess::ExitStatus status) {
        choose(status == QProcess::NormalExit && code == 0);
    });
    connect(sudo, &QProcess::errorOccurred, this, [choose](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            choose(false);
    });
    sudo->start("sudo", {"-n", "true"});
}

void Backend::startHelper(const QStringList &command, const QStringList &arguments, Stage success) {
    auto *process = new QProcess(this);
    auto finish = [this, process, success](Error error, const QString &detail) {
        process->disconnect(this);
        process->deleteLater();
        if (error == NoError)
            setStage(success);
        else
            fail(error, detail);
        m_locker.reset();
    };
    connect(process, &QProcess::finished, this,
            [finish, process, pkexec = command.first() == "pkexec"](int code, QProcess::ExitStatus status) {
                const QString detail = QString::fromUtf8(process->readAllStandardError()).trimmed();
                if (status == QProcess::NormalExit && code == 0)
                    finish(NoError, {});
                else if (pkexec && (code == 126 || code == 127))
                    finish(NotAuthorized, {}); // Dismissed, or not allowed.
                else
                    finish(ApplyFailed, detail.section('\n', -1));
            });
    connect(process, &QProcess::errorOccurred, this, [finish, process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish(ApplyFailed, process->errorString());
    });
    process->start(command.first(), command.mid(1) + arguments);
}

void Backend::showSample(const QString &stage) {
    m_sample = true;
    m_countryCode = "US";
    m_address = "203.0.113.24";
    m_progress = 0.62;
    emit progressChanged();
    if (stage == "testing") {
        setStage(Testing);
        return;
    }
    if (stage == "failed") {
        fail(NoServers);
        return;
    }
    m_tested = 1127;
    m_responding = 684;
    m_ipv4 = {QVariantMap{{"ip", "9.9.9.9"}, {"provider", "Quad9"}, {"ms", 8.4}},
              QVariantMap{{"ip", "208.67.222.222"}, {"provider", "Cisco OpenDNS, LLC"}, {"ms", 9.7}}};
    m_ipv6 = {QVariantMap{{"ip", "2001:4860:4860::8888"}, {"provider", "Google"}, {"ms", 11.2}},
              QVariantMap{{"ip", "2001:4860:4860::8844"}, {"provider", "Google"}, {"ms", 11.9}}};
    m_intercepted = stage == "intercepted";
    setStage(Applied);
}
