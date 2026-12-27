#include "../src/UpdateService.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>

namespace {
int checks = 0;
void check(bool value, const char *description) {
    ++checks;
    if (!value) throw std::runtime_error(description);
}
struct Response { int status = 200; QByteArray body; QByteArray headers; };
class HttpFixture {
public:
    QTcpServer server;
    QList<Response> responses;
    int requests = 0;
    HttpFixture() {
        check(server.listen(QHostAddress::LocalHost), "listen on local test server");
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            while (auto *socket = server.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QIODevice::readyRead, socket, [this, socket] {
                    if (socket->property("responded").toBool()) return;
                    auto request = socket->property("request").toByteArray() + socket->readAll();
                    socket->setProperty("request", request);
                    if (!request.contains("\r\n\r\n")) return;
                    socket->setProperty("responded", true);
                    const auto response = responses.value(requests++, {500, "unexpected request", {}});
                    socket->write("HTTP/1.1 " + QByteArray::number(response.status) + " Test\r\nContent-Length: " +
                                  QByteArray::number(response.body.size()) + "\r\nConnection: close\r\n" +
                                  response.headers + "\r\n" + response.body);
                    socket->disconnectFromHost();
                });
            }
        });
    }
    QUrl url(const QString &path) const {
        return QUrl(QString("http://127.0.0.1:%1/%2").arg(server.serverPort()).arg(path));
    }
};
QJsonObject release() {
    const QJsonObject asset{
        {"name", "Worldbench-0.26.3-pre.2-win-x64.zip"}, {"size", 123},
        {"digest", "sha256:" + QString(64, 'a')},
        {"browser_download_url", "https://github.com/DanielFQZ/Worldbench/releases/download/v0.26.3-pre.2/Worldbench-0.26.3-pre.2-win-x64.zip"}};
    return {{"tag_name", "v0.26.3-pre.2"}, {"draft", false},
            {"body", "修复更新检查"}, {"assets", QJsonArray{asset}}};
}
QByteArray manifest(QJsonObject r = release()) {
    return QJsonDocument(QJsonObject{{"schema", 1}, {"releases", QJsonArray{r}}}).toJson();
}
QByteArray api() { return QJsonDocument(QJsonArray{release()}).toJson(); }
} // namespace

class UpdateServiceTests {
public:
    static void run() {
        const auto args = UpdateService::installerParameters("E:/Program Files/Worldbench", "C:/中文/log file.log", 123);
        check(args.contains("/VERYSILENT") && args.contains("/SUPPRESSMSGBOXES") && args.contains("/NORESTART"), "installer skips wizard and suppresses reboot");
        check(args.contains("/WBPID=123") && args.contains("/WBAUTOUPDATE=1") && args.contains("/NOCLOSEAPPLICATIONS"), "installer waits for authorized editor exit without force closing others");
        check(args.contains("/DIR=\"E:\\Program Files\\Worldbench\"") && args.contains("/LOG=\"C:\\中文\\log file.log\""), "silent update preserves quoted original directory and log");
        {
            QTemporaryDir directory;
            QFile file(directory.filePath("nested-file.bin"));
            check(file.open(QIODevice::WriteOnly) && file.write("fixture") == 7, "create permission fixture");
            file.close();
            QString reason;
            check(UpdateService::canUpdateInPlace(directory.path(), reason), "user-owned directory accepts in-place update");
            check(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::ReadUser), "make read-only fixture");
            check(!UpdateService::canUpdateInPlace(directory.path(), reason) && reason.contains("nested-file.bin"), "nested read-only file routes to installer");
            file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadUser | QFileDevice::WriteUser);
        }
        {
            HttpFixture http;
            http.responses = {{200, manifest(), {}}};
            UpdateService service;
            service.m_checkEndpoints = {http.url("feed"), http.url("api")};
            QSignalSpy finished(&service, &UpdateService::checkFinished);
            service.checkForUpdates();
            service.checkForUpdates(); // No duplicate concurrent request.
            check(QTest::qWaitFor([&] { return !service.checking(); }, 5000), "static check completes");
            check(http.requests == 1 && finished.count() == 1, "valid static feed never consumes API quota");
            check(service.updateAvailable() && service.latestVersion() == "v0.26.3-pre.2", "feed includes prerelease upgrade");
            check(service.m_archiveAsset.sha256.size() == 64 && service.m_archiveAsset.size == 123, "download integrity metadata retained");
            service.m_currentVersion = "0.26.3-pre.2";
            check(service.parseRelease(manifest(), true) && !service.updateAvailable() && service.status().contains("最新版本"), "current version has explicit feedback");
            service.m_currentVersion = "0.26.4";
            check(service.parseRelease(manifest(), true) && !service.updateAvailable(), "older static feed never downgrades");
            const auto stable = manifest().replace("0.26.3-pre.2", "1.1.0");
            service.m_currentVersion = "1.1.0-pre.73";
            check(service.parseRelease(stable, true) && service.updateAvailable() && service.latestVersion() == "v1.1.0",
                  "final release supersedes the last preview");
            service.m_currentVersion = "1.1.0";
            check(service.parseRelease(manifest().replace("0.26.3-pre.2", "1.1.0-pre.73"), true) && !service.updateAvailable(),
                  "cached preview cannot replace the final release");
            check(service.parseRelease(manifest().replace("0.26.3-pre.2", "1.2.0-pre.1"), true) &&
                  service.updateAvailable() && service.latestVersion()=="v1.2.0-pre.1",
                  "1.1.0 accepts the next minor preview");
            const auto preview = manifest().replace("0.26.3-pre.2", "1.2.0-pre.12");
            check(service.parseRelease(preview, true) && service.updateAvailable(), "1.1.0 accepts the renderer preview");
            service.m_currentVersion = "1.2.0-pre.11";
            check(service.parseRelease(preview, true) && service.updateAvailable(), "pre.11 can update to pre.12");
            service.m_currentVersion = "1.2.0-pre.12";
            check(service.parseRelease(preview, true) && !service.updateAvailable(), "the installed preview is current");
            auto finalRelease = release();
            finalRelease["prerelease"] = false;
            const auto stable120 = manifest(finalRelease).replace("0.26.3-pre.2", "1.2.0");
            check(service.parseRelease(stable120, true) && service.updateAvailable() && service.latestVersion() == "v1.2.0",
                  "1.2.0 final replaces pre.12");
            service.m_currentVersion = "1.1.0";
            check(service.parseRelease(stable120, true) && service.updateAvailable(), "1.1.0 can upgrade directly to 1.2.0");
            service.m_currentVersion = "1.2.0";
            check(service.parseRelease(preview, true) && !service.updateAvailable(), "a cached pre.12 cannot downgrade 1.2.0");
            check(service.parseRelease(stable120, true) && !service.updateAvailable(), "1.2.0 does not offer itself");
        }
        for (const auto response : {Response{404, "not found", {}}, Response{200, "invalid", {}},
                                    Response{200, "{\"schema\":2,\"releases\":[]}", {}}}) {
            HttpFixture http;
            http.responses = {response, {200, api(), {}}};
            UpdateService service;
            service.m_checkEndpoints = {http.url("feed"), http.url("api")};
            QSignalSpy finished(&service, &UpdateService::checkFinished);
            service.checkForUpdates();
            check(QTest::qWaitFor([&] { return !service.checking(); }, 5000), "fallback check completes");
            check(http.requests == 2 && service.updateAvailable() && finished.count() == 1, "bad static feed falls back once to API");
        }
        {
            HttpFixture http;
            http.responses = {{503, "unavailable", {}},
                              {403, "{\"message\":\"API rate limit exceeded\"}", "X-RateLimit-Remaining: 0\r\n"},
                              {200, manifest(), {}}};
            UpdateService service;
            service.m_checkEndpoints = {http.url("feed"), http.url("api")};
            service.checkForUpdates();
            check(QTest::qWaitFor([&] { return !service.checking(); }, 5000), "limited check completes");
            check(!service.updateAvailable() && service.status().contains("HTTP 403") && service.status().contains("额度"), "rate limit clearly diagnosed");
            check(service.releaseUrl() == "https://github.com/DanielFQZ/Worldbench/releases", "release page available even on total failure");
            service.checkForUpdates();
            check(QTest::qWaitFor([&] { return !service.checking(); }, 5000) && service.updateAvailable(), "retry recovers after failed check");
        }
        {
            HttpFixture http;
            http.responses = {{200, QByteArray(2 * 1024 * 1024 + 1, 'x'), {}}, {429, "limited", {}}};
            UpdateService service;
            service.m_checkEndpoints = {http.url("feed"), http.url("api")};
            service.checkForUpdates();
            check(QTest::qWaitFor([&] { return !service.checking(); }, 5000), "oversized reply completes");
            check(!service.updateAvailable() && service.status().contains("过大") && service.status().contains("429"), "oversized and limited responses rejected");
        }
        for (const QString mutation : {"host", "http", "hash", "size", "path", "draft"}) {
            auto r = release(); auto a = r["assets"].toArray()[0].toObject();
            if (mutation == "host") a["browser_download_url"] = "https://example.com/app.zip";
            if (mutation == "http") a["browser_download_url"] = a["browser_download_url"].toString().replace("https:", "http:");
            if (mutation == "hash") a["digest"] = "sha256:invalid";
            if (mutation == "size") a["size"] = -1;
            if (mutation == "path") a["name"] = "../../Worldbench-0.26.3-pre.2-win-x64.zip";
            if (mutation == "draft") r["draft"] = true;
            r["assets"] = QJsonArray{a};
            UpdateService service;
            check(!service.parseRelease(manifest(r), true) && !service.updateAvailable(), "invalid or unpublished manifest rejected");
        }
        {
            const QByteArray data(2 * 1024 * 1024 + 177, 'w');
            HttpFixture http;
            http.responses = {{200, data, {}}, {200, data, {}}};
            UpdateService service;
            service.m_updateAvailable = true;
            UpdateService::ReleaseAsset asset{"Worldbench-stream-win-x64.zip", http.url("stream"), true,
                                              QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex(),
                                              data.size()};
            QSignalSpy ready(&service, &UpdateService::installReady);
            service.download(asset);
            const auto aborted = QFileInfo(service.m_downloadPath).absolutePath();
            check(service.m_reply && service.m_reply->readBufferSize() > 0 &&
                  service.m_reply->readBufferSize() <= 256 * 1024, "bounded download buffer");
            service.m_reply->abort();
            check(QTest::qWaitFor([&]{return !service.downloading() && !QFileInfo::exists(aborted);},5000) &&
                  !service.ready() && ready.isEmpty(), "cancel removes staged download directory");
            service.download(asset);
            check(QTest::qWaitFor([&]{return !service.downloading();},5000) && service.ready() &&
                  ready.size()==1, "retry verifies a multi-buffer download");
            QFile file(service.m_downloadPath);
            check(file.open(QIODevice::ReadOnly) && file.readAll()==data,"exact streamed update bytes");
            file.close();
            const auto superseded = QFileInfo(service.m_downloadPath).absolutePath();
            auto unwritable = asset;
            unwritable.name = "missing/Worldbench-stream-win-x64.zip";
            service.download(unwritable);
            check(!QFileInfo::exists(superseded), "replacement releases the previous unclaimed package");
            check(!service.downloading() && !service.ready() && ready.size()==1 &&
                  !QFile::exists(service.m_downloadPath),"staging open failure never starts an installer");
            QString interrupted;
            {
                UpdateService closing;
                closing.download(asset);
                interrupted = QFileInfo(closing.m_downloadPath).absolutePath();
            }
            check(QTest::qWaitFor([&]{return !QFileInfo::exists(interrupted);},5000),
                  "closing service releases an unfinished transfer");
        }
        {
            const QByteArray data("verified staging fixture");
            HttpFixture http;
            http.responses = {{200, data, {}}, {200, manifest(), {}}, {200, data, {}}, {200, data, {}}};
            UpdateService::ReleaseAsset asset{"Worldbench-stage-win-x64.zip", http.url("stage"), true,
                                              QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex(),
                                              data.size()};
            const auto stage = [&](UpdateService &service) {
                service.download(asset);
                check(QTest::qWaitFor([&]{return !service.downloading();}, 5000) && service.ready() &&
                      QFileInfo::exists(service.m_downloadPath), "verified package awaits user consent");
                return service.m_downloadPath;
            };
            QString abandoned;
            {
                UpdateService service;
                service.m_updateAvailable = true;
                service.m_checkEndpoints = {http.url("feed")};
                QSignalSpy ready(&service, &UpdateService::installReady);
                const auto path = stage(service);
                // Leave the first installReady unanswered as a cancelled save prompt would.
                service.installUpdate();
                check(ready.size() == 2 && http.requests == 1 && QFileInfo::exists(path),
                      "retry reuses the verified package without a new transfer");
                service.m_launching = true;
                service.checkForUpdates();
                service.installUpdate();
                check(!service.checking() && ready.size() == 2 && QFileInfo::exists(path),
                      "reentrant actions cannot replace a package during launch");
                service.m_launching = false;
                service.checkForUpdates();
                check(!service.ready() && !QFileInfo::exists(QFileInfo(path).absolutePath()),
                      "rechecking removes a package with no external owner");
                check(QTest::qWaitFor([&]{return !service.checking();}, 5000) && service.updateAvailable(),
                      "recheck completes after staging cleanup");
                abandoned = QFileInfo(stage(service)).absolutePath();
            }
            check(!QFileInfo::exists(abandoned), "exit removes a verified package before handoff");
            QString handedOff;
            {
                UpdateService service;
                handedOff = stage(service);
                service.handOffDownload();
                check(!service.ready(), "handed-off package cannot be launched again");
            }
            check(QFileInfo::exists(handedOff), "external owner retains package through editor exit");
            check(QFile::remove(handedOff) && QDir().rmdir(QFileInfo(handedOff).absolutePath()),
                  "fixture consumer removes its package");
        }
        for (const QByteArray data : {QByteArray("verified update content"), QByteArray(23, 'x'), QByteArray("short"), QByteArray(24, 'x')}) {
            HttpFixture http; http.responses = {{200, data, {}}};
            const QByteArray expected("verified update content");
            UpdateService service;
            service.m_updateAvailable = true;
            QSignalSpy ready(&service, &UpdateService::installReady);
            service.download({"Worldbench-fixture-win-x64.zip", http.url("download"), true,
                              QCryptographicHash::hash(expected, QCryptographicHash::Sha256).toHex(), expected.size()});
            check(QTest::qWaitFor([&] { return !service.downloading(); }, 5000), "download completes");
            if (data == expected) {
                QFile file(service.m_downloadPath);
                check(service.ready() && ready.count() == 1 && file.open(QIODevice::ReadOnly) && file.readAll() == expected,
                      "verified complete download alone becomes installable");
            } else check(!service.ready() && ready.isEmpty() && !QFile::exists(service.m_downloadPath), "bad or truncated download never installs");
        }
    }
    static void permissionCheck(const QString &path) {
        QString reason;
        const bool allowed = UpdateService::canUpdateInPlace(path, reason);
        std::cout << "in_place=" << allowed << " " << reason.toStdString() << std::endl;
        check(!allowed, "protected installation must use installer");
    }
    static void live(bool download) {
        UpdateService service;
        service.m_currentVersion = "0.26.2-pre.3-updatetest";
        service.checkForUpdates();
        check(QTest::qWaitFor([&] { return !service.checking(); }, 25000), "live check completes");
        std::cout << service.status().toStdString() << std::endl;
        check(service.updateAvailable() && service.m_checkSource == 0, "public static feed works without GitHub API");
        if (download) {
            // No applyUpdate call: exercise public download and hash validation without replacing an installation.
            service.installUpdate();
            check(QTest::qWaitFor([&] { return !service.downloading(); }, 180000), "live download completes");
            std::cout << service.status().toStdString() << std::endl;
            check(service.ready(), "public update ZIP passes SHA256 and byte-length checks");
            // The caller consumes this verified package after the test process exits.
            const auto verified = service.m_downloadPath;
            service.handOffDownload();
            std::cout << "verified_download=" << verified.toStdString() << std::endl;
        }
    }
};
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    app.setApplicationName("Worldbench update tests");
    app.setApplicationVersion("0.26.2-pre.3-updatetest");
    try {
        if (app.arguments().contains("--permission-check")) UpdateServiceTests::permissionCheck(app.arguments().value(app.arguments().indexOf("--permission-check")+1));
        else if (app.arguments().contains("--live-check")) UpdateServiceTests::live(app.arguments().contains("--download"));
        else UpdateServiceTests::run();
        std::cout << "PASS " << checks << " update checks" << std::endl;
        return 0;
    } catch (const std::exception &e) { std::cerr << "FAIL " << e.what() << std::endl; return 1; }
}
