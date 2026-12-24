#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#include <arpa/inet.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

#include "backend.h"
#include "dnsprobe.h"
#include "selector.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

QByteArray contents(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QString text(QQuickWindow *window, const QString &card, const QString &label) {
    return item(item(window->contentItem(), card), label)->property("text").toString();
}

QJsonArray parsed(const QByteArray &json) {
    return QJsonDocument::fromJson(json).array();
}

// The reply a server would send to this query, NXDOMAIN without addresses.
QByteArray reply(const QByteArray &query, const QList<quint32> &addresses) {
    QByteArray packet = query;
    packet[2] = char(0x81);
    packet[3] = char(addresses.isEmpty() ? 0x83 : 0x80);
    packet[7] = char(addresses.size());
    for (quint32 address : addresses) {
        packet += QByteArray::fromHex("c00c000100010000003c0004");
        packet += QByteArray::fromHex(QByteArray::number(address, 16).rightJustified(8, '0'));
    }
    return packet;
}

// Resolvers on loopback addresses, each with its own delay and honesty. They
// answer from a thread, since the selector blocks the one it runs on.
class FakeDns {
public:
    ~FakeDns() {
        m_stop = true;
        if (m_thread.joinable())
            m_thread.join();
        for (const Server &server : m_servers)
            close(server.fd);
    }

    // `lag` holds back every reply, and one query in `lossy` is dropped, as a
    // busy or bad network does whichever server is asked.
    bool start(int lag = 0, int lossy = 0) {
        m_lossy = lossy;
        // Address, delay, whether it invents names, whether it forges known ones.
        m_servers = {{2, 40, false, false}, {3, 15, false, false}, {4, 1, true, false},
                     {5, 1, false, true},   {7, 80, false, false}};
        for (Server &server : m_servers) {
            server.delay += lag;
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(0x7f000000 | server.host);
            address.sin_port = htons(m_port);
            server.fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
            if (bind(server.fd, reinterpret_cast<sockaddr *>(&address), sizeof address) != 0)
                return false;
            socklen_t size = sizeof address;
            getsockname(server.fd, reinterpret_cast<sockaddr *>(&address), &size);
            m_port = ntohs(address.sin_port);
        }
        m_thread = std::thread([this] { serve(); });
        return true;
    }

    QByteArray list() const {
        QByteArrayList entries;
        for (int host : {2, 3, 4, 5, 6, 7})
            entries << "{\"ip\":\"127.0.0." + QByteArray::number(host) + "\",\"as_org\":\"Fake\",\"reliability\":1,\"error\":\"\"}";
        return "[" + entries.join(',') + "]";
    }
    QList<Selector::Candidate> candidates() const { return Selector::parseList(parsed(list()), false); }

    Selector::Options options() const {
        Selector::Options options;
        options.port = m_port;
        options.timeoutMs = 300;
        options.slowestMs = 1500;
        options.landmarks = {"127.0.0.2", "127.0.0.3"};
        options.rounds = 2;
        options.references = {{"known.example", {0x01010101}}};
        options.blackhole = "127.0.0.250";
        return options;
    }

    // A backend that reads its country and list from files, and whose helper
    // notes what it was asked to do.
    Backend::Config config(const QString &directory) const {
        const QByteArray applied = "'" + directory.toUtf8() + "/applied'";
        write(directory + "/where", "ip=203.0.113.9\nloc=US\n");
        write(directory + "/us.json", list());
        write(directory + "/helper", "#!/bin/bash\nif [[ $1 == apply ]]; then echo \"$*\" >" + applied + "; else rm " + applied + "; fi\n");
        Backend::Config config;
        config.locators = {QUrl("file:///nowhere"), QUrl::fromLocalFile(directory + "/where")};
        config.list = "file://" + directory + "/%1.json";
        config.bundled = directory + "/bundled.json";
        config.dataDirectory = directory + "/data";
        config.helper = {"bash", directory + "/helper"};
        config.appliedFile = directory + "/applied";
        config.publicOnly = false;
        config.options = options();
        return config;
    }

private:
    struct Server {
        quint32 host;
        int delay;
        bool invents;
        bool forges;
        int fd = -1;
        int asked = 0;
    };
    struct Due {
        std::chrono::steady_clock::time_point at;
        int fd;
        sockaddr_in to;
        QByteArray packet;
    };

    void serve() {
        std::vector<Due> due;
        while (!m_stop) {
            for (Server &server : m_servers) {
                char buffer[512];
                sockaddr_in from{};
                socklen_t size = sizeof from;
                const ssize_t got = recvfrom(server.fd, buffer, sizeof buffer, 0, reinterpret_cast<sockaddr *>(&from), &size);
                if (got < 12 || (m_lossy && ++server.asked % m_lossy == 0))
                    continue;
                const QByteArray query(buffer, got);
                QList<quint32> addresses{0x0a0b0c0d};
                if (query.contains("known"))
                    addresses = {server.forges ? 0x06060606u : 0x01010101u};
                else if (query.contains("dns-scout-") && !server.invents)
                    addresses.clear();
                due.push_back({std::chrono::steady_clock::now() + std::chrono::milliseconds(server.delay), server.fd, from,
                               reply(query, addresses)});
            }
            for (size_t i = 0; i < due.size();) {
                if (std::chrono::steady_clock::now() < due[i].at) {
                    ++i;
                    continue;
                }
                sendto(due[i].fd, due[i].packet.constData(), size_t(due[i].packet.size()), 0,
                       reinterpret_cast<sockaddr *>(&due[i].to), sizeof due[i].to);
                due.erase(due.begin() + long(i));
            }
            std::this_thread::sleep_for(std::chrono::microseconds(300));
        }
    }

    std::vector<Server> m_servers;
    std::thread m_thread;
    std::atomic_bool m_stop{false};
    quint16 m_port = 0;
    int m_lossy = 0;
};

} // namespace

class DnsScoutTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void aLanguagePickedInTheAppWinsAndIsRemembered() {
        QTemporaryDir dir;
        const QString desktop = dir.path() + "/language", own = dir.path() + "/config/language";
        QVERIFY(write(desktop, "zh-CN\n"));
        {
            Translator translator(desktop, ":/i18n", nullptr, own);
            QCOMPARE(translator.language(), QString("zh-CN"));
            QVERIFY(!QFile::exists(own));
            translator.choose("nonsense");
            QCOMPARE(translator.language(), QString("zh-CN"));
            translator.choose("es");
            QCOMPARE(translator.translate("Main", "Quit"), QString("Salir"));
        }
        Translator again(desktop, ":/i18n", nullptr, own);
        QCOMPARE(again.language(), QString("es"));
        // A saved language the app doesn't have is as good as none.
        QVERIFY(write(own, "xx\n"));
        QCOMPARE(Translator(desktop, ":/i18n", nullptr, own).language(), QString("zh-CN"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void queriesAndRepliesAreRead() {
        const QByteArray query = DnsProbe::buildQuery(0x1234, "a.example.com");
        QCOMPARE(query.toHex(), QByteArray("123401000001000000000000") + "0161076578616d706c6503636f6d0000010001");
        DnsProbe::Answer answer;
        QVERIFY(DnsProbe::parseReply(reply(query, {0x01020304}), query, &answer));
        QCOMPARE(answer.rcode, 0);
        QCOMPARE(answer.addresses, QList<quint32>{0x01020304});
        // Another query's reply, the query itself, and every cut-off packet.
        QVERIFY(!DnsProbe::parseReply(reply(DnsProbe::buildQuery(0x1235, "a.example.com"), {1}), query, &answer));
        QVERIFY(!DnsProbe::parseReply(reply(DnsProbe::buildQuery(0x1234, "b.example.com"), {1}), query, &answer));
        QVERIFY(!DnsProbe::parseReply(query, query, &answer));
        const QByteArray whole = reply(query, {1, 2});
        for (qsizetype size = 0; size < whole.size(); ++size)
            QVERIFY(!DnsProbe::parseReply(whole.left(size), query, &answer));
    }

    void listsKeepReliablePublicIpv4() {
        const auto found = Selector::parseList(parsed(R"([
            {"ip":"9.9.9.9","as_org":"Quad9","reliability":1,"error":""},
            {"ip":"9.9.9.9","as_org":"Again","reliability":1,"error":""},
            {"ip":"8.8.8.8","as_org":"","name":"dns.google.","reliability":0.95,"error":""},
            {"ip":"192.168.1.1","as_org":"Private","reliability":1,"error":""},
            {"ip":"4.4.4.4","as_org":"Flaky","reliability":0.4,"error":""},
            {"ip":"4.2.2.2","as_org":"Broken","reliability":1,"error":"timeout"},
            {"ip":"2001:4860:4860::8888","as_org":"Google","reliability":1,"error":""},
            {"ip":"--help","reliability":1,"error":""}])"));
        QCOMPARE(found.size(), 2);
        QCOMPARE(found[0].ip, QString("9.9.9.9"));
        QCOMPARE(found[0].provider, QString("Quad9"));
        QCOMPARE(found[1].provider, QString("dns.google."));
        QVERIFY(Selector::parseList(parsed("<html>")).isEmpty());
    }

    void updatesOnlyAddToAList() {
        const QJsonArray older = parsed(R"([{"ip":"9.9.9.9","reliability":0.5},{"ip":"8.8.8.8","reliability":1}])");
        const QJsonArray newer = parsed(R"([{"ip":"9.9.9.9","reliability":1},{"ip":"1.1.1.1","reliability":1},{"ip":"nonsense"}])");
        int added = -1;
        const QJsonArray merged = Selector::mergeLists(older, newer, &added);
        QCOMPARE(added, 1);
        QCOMPARE(merged.size(), 3);
        QCOMPARE(merged[0].toObject().value("reliability").toDouble(), 1.0);
        QCOMPARE(merged[1].toObject().value("ip").toString(), QString("8.8.8.8"));
        QCOMPARE(merged[2].toObject().value("ip").toString(), QString("1.1.1.1"));
    }

    void theBundleCoversTheWorld() {
        QFile file(":/nameservers.json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject countries = QJsonDocument::fromJson(file.readAll()).object();
        QVERIFY(countries.size() > 100);
        int servers = 0;
        for (const QJsonValue &country : countries)
            servers += int(country.toArray().size());
        QVERIFY(servers > 5000);
        for (const char *code : {"US", "CN", "JP", "DE"})
            QVERIFY2(Selector::parseList(countries.value(QLatin1String(code)).toArray()).size() >= 10, code);
    }

    void theBundleServesOfflineAndUpdatesStay() {
        FakeDns dns;
        QVERIFY(dns.start());
        QTemporaryDir dir;
        const auto config = dns.config(dir.path());
        // Offline with a release that knows this country and another.
        QVERIFY(QFile::remove(dir.path() + "/us.json"));
        QVERIFY(write(dir.path() + "/bundled.json", R"({"DE":[{"ip":"127.0.0.7","reliability":1}],
            "US":[{"ip":"127.0.0.2","reliability":1},{"ip":"127.0.0.7","reliability":1}]})"));
        Backend offline(config);
        offline.optimize();
        QTRY_COMPARE_WITH_TIMEOUT(offline.stage(), Backend::Applied, 20000);
        QCOMPARE(offline.ipv4()[0].toMap().value("ip").toString(), QString("127.0.0.2"));
        QCOMPARE(offline.added(), 0);

        // Online the country gains a server, which is there offline afterwards.
        QVERIFY(write(dir.path() + "/us.json", R"([{"ip":"127.0.0.3","reliability":1},{"ip":"127.0.0.2","reliability":1}])"));
        Backend online(config);
        online.optimize();
        QTRY_COMPARE_WITH_TIMEOUT(online.stage(), Backend::Applied, 20000);
        QCOMPARE(online.added(), 1);
        QCOMPARE(QDir(dir.path() + "/data").entryList(QDir::Files), QStringList{"us.json"});
        QVERIFY(QFile::remove(dir.path() + "/us.json"));
        Backend after(config);
        after.optimize();
        QTRY_COMPARE_WITH_TIMEOUT(after.stage(), Backend::Applied, 20000);
        QCOMPARE(after.ipv4()[0].toMap().value("ip").toString(), QString("127.0.0.3"));
        QCOMPARE(after.added(), 0);
    }

    void locationsAreRead() {
        using Location = QPair<QString, QString>;
        QCOMPARE(Backend::parseLocation("fl=1\nip=1.2.3.4\nloc=US\n"), Location("US", "1.2.3.4"));
        QCOMPARE(Backend::parseLocation(R"({"ip":"::1","country":"DE"})"), Location("DE", "::1"));
        QCOMPARE(Backend::parseLocation(R"({"ip":"1.2.3.4","country":"Japan","country_code":"JP"})"),
                 Location("JP", "1.2.3.4"));
        for (const char *bad : {"", "<html>", "loc=XX\n", "loc=T1\n", "loc=../\n", R"({"country":"../x"})"})
            QVERIFY(Backend::parseLocation(bad).first.isEmpty());
    }

    void theFastestHonestServersWin() {
        FakeDns dns;
        QVERIFY(dns.start());
        std::atomic_bool cancel{false};
        const auto outcome = Selector::run(dns.candidates(), dns.options(), cancel);
        QCOMPARE(outcome.ipv4.size(), 2);
        // .4 is quickest but invents addresses, .5 forges a known name, .6 is dead.
        QCOMPARE(outcome.ipv4[0].candidate.ip, QString("127.0.0.3"));
        QCOMPARE(outcome.ipv4[1].candidate.ip, QString("127.0.0.2"));
        QVERIFY(outcome.ipv4[0].ms >= 15 && outcome.ipv4[0].ms < outcome.ipv4[1].ms);
        QCOMPARE(outcome.responding, 5);
        QCOMPARE(outcome.ipv6.size(), 2);
        QVERIFY(!outcome.intercepted);

        auto intercepted = dns.options();
        intercepted.blackhole = "127.0.0.2";
        QVERIFY(Selector::run(dns.candidates(), intercepted, cancel).intercepted);
        cancel = true;
        QVERIFY(Selector::run(dns.candidates(), dns.options(), cancel).ipv4.isEmpty());
    }

    // A download that fills the connection holds back every reply alike.
    void aSlowNetworkStillFindsServers() {
        FakeDns dns;
        QVERIFY(dns.start(500));
        std::atomic_bool cancel{false};
        const auto outcome = Selector::run(dns.candidates(), dns.options(), cancel);
        QCOMPARE(outcome.ipv4.size(), 2);
        QCOMPARE(outcome.ipv4[0].candidate.ip, QString("127.0.0.3"));
        QCOMPARE(outcome.ipv4[1].candidate.ip, QString("127.0.0.2"));
        QVERIFY(outcome.ipv4[0].ms >= 500);
    }

    void aLossyNetworkStillFindsServers() {
        FakeDns dns;
        QVERIFY(dns.start(0, 5));
        std::atomic_bool cancel{false};
        auto options = dns.options();
        options.rounds = 5; // Fifteen queries each, so all lose the same three.
        const auto outcome = Selector::run(dns.candidates(), options, cancel);
        QCOMPARE(outcome.ipv4.size(), 2);
        QCOMPARE(outcome.ipv4[0].candidate.ip, QString("127.0.0.3"));
        QCOMPARE(outcome.ipv4[1].candidate.ip, QString("127.0.0.2"));
    }

    // The two quickest are both dishonest, so the ones behind them are tried.
    void theNextInLineReplaceDishonestWinners() {
        FakeDns dns;
        QVERIFY(dns.start());
        std::atomic_bool cancel{false};
        auto options = dns.options();
        options.finalists = 2;
        const auto outcome = Selector::run(dns.candidates(), options, cancel);
        QCOMPARE(outcome.ipv4.size(), 2);
        QCOMPARE(outcome.ipv4[0].candidate.ip, QString("127.0.0.3"));
        QCOMPARE(outcome.ipv4[1].candidate.ip, QString("127.0.0.2"));
    }

    void aRunEndsWithTheWinnersApplied() {
        FakeDns dns;
        QVERIFY(dns.start());
        QTemporaryDir dir;
        Backend backend(dns.config(dir.path()));
        QVERIFY(!backend.restorable());
        backend.optimize();
        QVERIFY(backend.busy());
        QTRY_COMPARE_WITH_TIMEOUT(backend.stage(), Backend::Applied, 20000);
        QCOMPARE(backend.countryCode(), QString("US"));
        QCOMPARE(backend.address(), QString("203.0.113.9"));
        QCOMPARE(contents(dir.path() + "/applied").trimmed(),
                 QByteArray("apply 127.0.0.3 127.0.0.2 2001:4860:4860::8888 2001:4860:4860::8844"));
        QVERIFY(backend.restorable());

        // With the list gone, the saved copy still does.
        QVERIFY(QFile::remove(dir.path() + "/us.json"));
        backend.optimize();
        QTRY_COMPARE_WITH_TIMEOUT(backend.stage(), Backend::Applied, 20000);
        QVERIFY(!backend.listMissing());

        backend.restore();
        QTRY_COMPARE(backend.stage(), Backend::Restored);
        QVERIFY(!backend.restorable());

        // From the same address, a full field's best are timed again without
        // the list: neither it nor its saved copy is there to read.
        auto config = dns.config(dir.path());
        config.options.finalists = 4;
        QVERIFY(write(dir.path() + "/us.json", dns.list()));
        Backend repeat(config);
        repeat.optimize();
        QTRY_COMPARE_WITH_TIMEOUT(repeat.stage(), Backend::Applied, 20000);
        QVERIFY(QFile::remove(dir.path() + "/us.json"));
        QVERIFY(QFile::remove(dir.path() + "/data/us.json"));
        repeat.optimize();
        QTRY_COMPARE_WITH_TIMEOUT(repeat.stage(), Backend::Applied, 20000);
        QVERIFY(!repeat.listMissing());
    }

    void failuresChangeNothingAndSaySo() {
        FakeDns dns;
        QVERIFY(dns.start());
        QTemporaryDir dir;
        auto config = dns.config(dir.path());
        config.locators = {QUrl::fromLocalFile(dir.path() + "/missing")};
        Backend lost(config);
        lost.optimize();
        QTRY_COMPARE(lost.stage(), Backend::Failed);
        QCOMPARE(lost.error(), Backend::NoCountry);

        config = dns.config(dir.path());
        QVERIFY(write(dir.path() + "/us.json", R"([{"ip":"127.0.0.4","reliability":1,"error":""}])"));
        Backend none(config);
        none.optimize();
        QTRY_COMPARE_WITH_TIMEOUT(none.stage(), Backend::Failed, 20000);
        QCOMPARE(none.error(), Backend::NoServers);
        QVERIFY(!QFile::exists(dir.path() + "/applied"));

        config = dns.config(dir.path());
        QVERIFY(write(dir.path() + "/helper", "#!/bin/bash\necho first >&2\necho went wrong >&2\nexit 1\n"));
        Backend refused(config);
        refused.optimize();
        QTRY_COMPARE_WITH_TIMEOUT(refused.stage(), Backend::Failed, 20000);
        QCOMPARE(refused.error(), Backend::ApplyFailed);
        QCOMPARE(refused.errorDetail(), QString("went wrong"));
    }

    // The privileged script, writing under a temp folder, with every system
    // command it calls replaced.
    void theHelperWritesRestoresAndRollsBack() {
        QTemporaryDir dir;
        const QString conf = dir.path() + "/etc/systemd/resolved.conf.d/90-dns-scout.conf";
        const QString nm = dir.path() + "/etc/NetworkManager/conf.d/90-dns-scout.conf";
        QVERIFY(QDir().mkpath(dir.path() + "/bin"));
        for (const char *name : {"systemctl", "nmcli", "resolvectl"}) {
            const QString path = dir.path() + "/bin/" + name;
            QVERIFY(write(path, "#!/bin/bash\n[[ $1 != query || ! -e '" + dir.path().toUtf8() + "/broken' ]]\n"));
            QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        }
        // The script pins its PATH, so the test runs a copy with the fakes first.
        QByteArray script = contents(QString(SOURCE_DIR) + "/share/dns-scout-apply");
        QVERIFY(script.contains("export PATH="));
        script.replace("export PATH=", "export PATH=" + dir.path().toUtf8() + "/bin:");
        QVERIFY(write(dir.path() + "/helper", script));
        auto run = [&](const QStringList &arguments) {
            QProcess process;
            auto environment = QProcessEnvironment::systemEnvironment();
            environment.insert("DNS_SCOUT_ROOT", dir.path());
            process.setProcessEnvironment(environment);
            process.start("bash", QStringList{dir.path() + "/helper"} + arguments);
            process.waitForFinished();
            return process.exitCode();
        };

        for (const QStringList &bad : {QStringList{}, {"apply"}, {"apply", "example.com"}, {"apply", "1.1.1.1\nDNS=6.6.6.6"},
                                       {"apply", "1.1.1.1", "$(id)"}, {"apply", "::1%eth0"}, {"nonsense"}})
            QVERIFY(run(bad) != 0);
        QVERIFY(!QFile::exists(conf));

        QCOMPARE(run({"apply", "9.9.9.9", "2001:4860:4860::8888"}), 0);
        QVERIFY(contents(conf).contains("\nDNS=\nDNS=9.9.9.9 2001:4860:4860::8888\nDomains=~.\n"));
        QVERIFY(!QFile::exists(nm));

        // Names stop resolving: the file from before comes back.
        const QByteArray before = contents(conf);
        QVERIFY(write(dir.path() + "/broken", "x"));
        QVERIFY(run({"apply", "8.8.8.8"}) != 0);
        QCOMPARE(contents(conf), before);
        QVERIFY(QFile::remove(dir.path() + "/broken"));

        // A provider set through Omarchy is outranked in NetworkManager too.
        QVERIFY(QDir().mkpath(QFileInfo(nm).path()));
        QVERIFY(write(QFileInfo(nm).path() + "/20-omarchy-dns.conf", "[global-dns-domain-*]\nservers=1.1.1.1\n"));
        QCOMPARE(run({"apply", "9.9.9.9", "8.8.8.8"}), 0);
        QVERIFY(contents(nm).contains("servers=9.9.9.9,8.8.8.8\n"));
        QCOMPARE(run({"restore"}), 0);
        QVERIFY(!QFile::exists(conf) && !QFile::exists(nm));
        QVERIFY(QFile::exists(QFileInfo(nm).path() + "/20-omarchy-dns.conf"));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "en\n"));
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakeDns dns;
        QVERIFY(dns.start());
        Backend backend(dns.config(dir.path()));

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        QTest::keyClick(window, Qt::Key_Space);
        QVERIFY(backend.busy());
        auto *button = item(window->contentItem(), "optimizeButton");
        QVERIFY(button);
        QVERIFY(!button->isEnabled());
        QTRY_COMPARE_WITH_TIMEOUT(backend.stage(), Backend::Applied, 20000);
        QVERIFY(button->isEnabled());
        QVERIFY(text(window, "first", "ip").contains("127.0.0.3"));
        QVERIFY(text(window, "second", "ip").contains("127.0.0.2"));
        static const QRegularExpression ms("^[0-9]+\\.[0-9] ms$");
        QVERIFY(ms.match(text(window, "first", "ms")).hasMatch());
        QCOMPARE(item(window->contentItem(), "country")->property("text").toString(), QString("United States"));

        // The button runs it again, and everything follows the language.
        QTest::mouseClick(window, Qt::LeftButton, {}, button->mapToScene(button->boundingRect().center()).toPoint());
        QVERIFY(backend.busy());
        QTRY_COMPARE_WITH_TIMEOUT(backend.stage(), Backend::Applied, 20000);
        QVERIFY(write(dir.path() + "/language", "zh-CN\n"));
        QTRY_COMPARE(button->property("text").toString(), QString("重新优选"));
        QCOMPARE(item(window->contentItem(), "country")->property("text").toString(), QString("美国"));

        // The buttons switch it from the window, and L goes round all three.
        for (const auto &[code, again, country] : {std::tuple("en", "Optimize again", "United States"),
                                                   std::tuple("es", "Optimizar de nuevo", "Estados Unidos"),
                                                   std::tuple("zh-CN", "重新优选", "美国")}) {
            auto *pick = item(window->contentItem(), QString("language-") + code);
            QVERIFY(pick);
            QTest::mouseClick(window, Qt::LeftButton, {}, pick->mapToScene(pick->boundingRect().center()).toPoint());
            QCOMPARE(button->property("text").toString(), QString(again));
            QCOMPARE(item(window->contentItem(), "country")->property("text").toString(), QString(country));
            QVERIFY(pick->property("current").toBool());
        }
        for (const char *code : {"en", "es", "zh-CN"}) {
            QTest::keyClick(window, Qt::Key_L);
            QCOMPARE(translator.language(), QString(code));
        }

        QTest::keyClick(window, Qt::Key_R);
        QTRY_COMPARE(backend.stage(), Backend::Restored);
        QVERIFY(!item(window->contentItem(), "restoreButton")->isEnabled());

        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(DnsScoutTests)
#include "dns-scout_tests.moc"
