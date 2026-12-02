#include "../service/analysis/analysisservice.h"
#include "../service/detectionworker.h"
#include "../service/inferencebudget.h"
#include "../view/analysis/analysispage.h"
#include "../view/apptheme.h"
#include <QCryptographicHash>
#include <QFontDatabase>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMediaPlayer>
#include <QProcess>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTableView>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtTest>
#include <future>
#include <opencv2/videoio.hpp>
#include <thread>

namespace {
QString modelPath, videoPath;
QJsonObject request(AnalysisService &s, QJsonObject query) {
    QSignalSpy ready(&s, &AnalysisService::resultReady);
    const auto id = s.query(query);
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 5000) {
        QCoreApplication::processEvents();
        for (const auto &v : ready)
            if (v[0].toULongLong() == id) {
                auto reply = v[1].toJsonObject();
                return reply;
            }
        QTest::qWait(5);
    }
    return {{"error", "query timed out"}};
}
bool command(AnalysisService &s, QJsonObject value) {
    QSignalSpy done(&s, &AnalysisService::commandFinished);
    s.command(value);
    if (done.isEmpty())
        done.wait(30000);
    if (done.isEmpty())
        return false;
    if (!done.last()[1].toBool())
        qWarning() << done.last()[2].toString();
    return done.last()[1].toBool();
}
QJsonArray tasks(AnalysisService &s) { return request(s, {{"kind", "tasks"}})["rows"].toArray(); }
QString state(AnalysisService &s, const QString &id) {
    for (const auto &v : request(s, {{"kind", "tasks"}, {"focus", id}})["rows"].toArray()) {
        const auto r = v.toObject();
        if (r["id"].toString() == id)
            return r["state"].toString();
    }
    return {};
}
bool complete(AnalysisService &s, int n) {
    const auto all = tasks(s);
    if (all.size() != n)
        return false;
    for (const auto &r : all)
        if (r.toObject()["state"] != "Completed")
            return false;
    return true;
}
qint64 scalar(const QString &dir, const QString &sql) {
    const auto name = QUuid::createUuid().toString();
    qint64 value = -1;
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(dir + "/analysis.sqlite");
        db.setConnectOptions("QSQLITE_OPEN_READONLY");
        if (db.open()) {
            QSqlQuery q(db);
            if (q.exec(sql) && q.next())
                value = q.value(0).toLongLong();
        }
    }
    QSqlDatabase::removeDatabase(name);
    return value;
}
QJsonObject import(const QStringList &paths, const QString &batch = "test") {
    return {{"action", "import"}, {"paths", QJsonArray::fromStringList(paths)},
            {"model", modelPath}, {"name", batch},
            {"threshold", .5},    {"interval", 500},
            {"gap", 3000}};
}
QByteArray hash(const QString &path) {
    QFile file(path);
    file.open(QIODevice::ReadOnly);
    QCryptographicHash h(QCryptographicHash::Sha256);
    h.addData(&file);
    return h.result();
}
} // namespace
class LocalAnalysisTests : public QObject {
    Q_OBJECT
    QTemporaryDir media;
    QString clip;
  private slots:
    void initTestCase() {
        cv::setNumThreads(4);
        QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyh.ttc");
        const QDir repository(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("../../../.."));
        modelPath =
            qEnvironmentVariable("SMART_MONITOR_TEST_MODEL", repository.filePath("models/yolov8n.onnx"));
        videoPath = qEnvironmentVariable("SMART_MONITOR_TEST_VIDEO",
                                         repository.filePath("artifacts/test-media/people-2s.avi"));
        qputenv("SMART_MONITOR_TEST_MODEL", modelPath.toUtf8());
        QVERIFY2(QFileInfo::exists(modelPath) && QFileInfo::exists(videoPath),
                 "Real model and test media are required, not silently skipped");
        cv::VideoCapture input(videoPath.toStdString());
        cv::Mat person;
        QVERIFY(input.read(person));
        clip = media.filePath("people.avi");
        cv::VideoWriter out(clip.toStdString(), cv::VideoWriter::fourcc('M', 'J', 'P', 'G'), 10,
                            person.size());
        QVERIFY(out.isOpened());
        for (int i = 0; i < 100; ++i)
            out.write(i < 20 || i >= 80 ? person : cv::Mat::zeros(person.size(), person.type()));
    }
    void sourcePreviewUnicodePagingAndResourceHysteresis() {
        QTemporaryDir dir;
        const auto unicode = dir.filePath(QString::fromUtf8("中文 空格视频.avi"));
        QVERIFY(QFile::copy(clip, unicode));
        AnalysisService s(dir.filePath("index"));
        s.setActor(17);
        QStringList paths;
        for (int n = 0; n < 55; ++n)
            paths << unicode;
        QVERIFY(command(s, import(paths, "中文批次")));
        const auto old = request(s, {{"kind", "tasks"}, {"page", 1}})["rows"].toArray().last().toObject();
        const auto focused = request(s, {{"kind", "tasks"}, {"focus", old["id"]}});
        QCOMPARE(focused["page"].toInt(), 1);
        const auto preview = request(s, {{"kind", "play"}, {"task", old["id"]}});
        QVERIFY2(!preview.contains("error"), qPrintable(preview["error"].toString()));
        QCOMPARE(preview["event"].toObject()["path"].toString(), unicode);
        for (int n = 0; n < 3; ++n)
            s.setResourceUsage(99, 99, 90);
        QVERIFY(request(s, {{"kind", "tasks"}})["throttled"].toBool());
        for (int n = 0; n < 5; ++n)
            s.setResourceUsage(10, 10, 10);
        QVERIFY(!request(s, {{"kind", "tasks"}})["throttled"].toBool());
        const QString batch = old["batch"].toString();
        QVERIFY(command(s, {{"action", "pause"}, {"batch", batch}}));
        QCOMPARE(scalar(dir.filePath("index"), "SELECT COUNT(*) FROM tasks WHERE state='Paused'"), 55);
        QVERIFY(command(s, {{"action", "resume"}, {"task", old["id"]}}));
        QVERIFY(command(s, {{"action", "start"}}));
        QTRY_COMPARE_WITH_TIMEOUT(state(s, old["id"].toString()), QString("Completed"), 60000);
    }
    void guestAndCommandIdempotence() {
        QTemporaryDir dir;
        AnalysisService s(dir.path());
        QVERIFY(!command(s, import({clip})));
        s.setActor(17);
        auto cmd = import({clip});
        cmd["id"] = "same-import";
        QVERIFY(command(s, cmd));
        QVERIFY(command(s, cmd));
        QCOMPARE(tasks(s).size(), 1);
        const auto row = tasks(s).first().toObject();
        QVERIFY(!command(s, {{"action", "cancel"}, {"task", row["id"]}, {"revision", 999}}));
        QVERIFY(command(s, {{"action", "cancel"}, {"task", row["id"]}}));
        QCOMPARE(state(s, row["id"].toString()), QString("Cancelled"));
    }
    void singleWriterLockAndInvalidInputs() {
        QTemporaryDir dir;
        AnalysisService first(dir.path());
        first.setActor(1);
        QVERIFY(command(first, import({dir.filePath("missing.avi")})));
        AnalysisService second(dir.path());
        second.setActor(2);
        QVERIFY(!command(second, import({clip})));
        QVERIFY(command(first, {{"action", "start"}}));
        const auto id = tasks(first).first().toObject()["id"].toString();
        QTRY_COMPARE_WITH_TIMEOUT(state(first, id), QString("Failed"), 10000);
        QVERIFY(scalar(dir.path(), "SELECT COUNT(*) FROM logs WHERE code='TASK_FAILED'") > 0);
        QCOMPARE(scalar(dir.path(), "SELECT COUNT(*) FROM results"), 0);
    }
    void realAnalysisCachePlaybackAndSourceIntegrity() {
        QTemporaryDir dir;
        const auto original = hash(clip);
        AnalysisService s(dir.path());
        s.setActor(17);
        QVERIFY(command(s, import({clip, clip})));
        QVERIFY(command(s, {{"action", "start"}}));
        QTRY_VERIFY_WITH_TIMEOUT(complete(s, 2), 60000);
        QCOMPARE(scalar(dir.path(), "SELECT COUNT(*) FROM results"), 1);
        QCOMPARE(scalar(dir.path(), "SELECT COUNT(*) FROM samples"), 20);
        QCOMPARE(scalar(dir.path(), "SELECT COUNT(*) FROM events"), 2);
        QCOMPARE(scalar(dir.path(), "SELECT COUNT(*) FROM logs WHERE code='CACHE_REUSED'"), 1);
        QCOMPARE(hash(clip), original);
        const auto task = tasks(s).first().toObject();
        const auto events = request(s, {{"kind", "events"}, {"task", task["id"]}})["rows"].toArray();
        QCOMPARE(events.size(), 2);
        const auto e = events.last().toObject();
        QVERIFY(QImageReader(e["image"].toString()).canRead());
        auto play = request(s, {{"kind", "play"}, {"task", task["id"]}, {"event", e["id"]}});
        QVERIFY2(!play.contains("error"), qPrintable(play["error"].toString()));
        AnalysisPlaybackView player;
        player.show();
        player.play(play["event"].toObject()["path"].toString(), 8000);
        auto mediaPlayer = player.findChild<QMediaPlayer *>();
        QVERIFY(mediaPlayer);
        QTRY_VERIFY_WITH_TIMEOUT(mediaPlayer->position() >= 7900, 10000);
        player.reset();
        QVERIFY(mediaPlayer->source().isEmpty());
        const auto changed = dir.filePath("replacement.avi");
        QFile f(changed);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("different content");
        f.close();
        QVERIFY(command(s, {{"action", "relocate"}, {"task", task["id"]}, {"path", changed}}));
        QVERIFY(request(s, {{"kind", "play"}, {"task", task["id"]}, {"event", e["id"]}}).contains("error"));
    }
    void pauseResumeCancelAndRestart() {
        QTemporaryDir dir;
        QString id;
        {
            AnalysisService s(dir.path());
            s.setActor(17);
            QVERIFY(command(s, import({clip})));
            id = tasks(s).first().toObject()["id"].toString();
            QVERIFY(command(s, {{"action", "start"}}));
            QTRY_VERIFY_WITH_TIMEOUT(scalar(dir.path(), "SELECT COUNT(*) FROM samples") >= 1, 30000);
            QVERIFY(command(s, {{"action", "pause"}, {"task", id}}));
            QCOMPARE(state(s, id), QString("Paused"));
            const auto count = scalar(dir.path(), "SELECT COUNT(*) FROM samples");
            QTest::qWait(150);
            QCOMPARE(scalar(dir.path(), "SELECT COUNT(*) FROM samples"), count);
        }
        {
            AnalysisService s(dir.path());
            s.setActor(17);
            QCOMPARE(state(s, id), QString("Paused"));
            QVERIFY(!request(s, {{"kind", "tasks"}})["queue"].toBool());
            QVERIFY(command(s, {{"action", "resume"}, {"task", id}}));
            QVERIFY(command(s, {{"action", "start"}}));
            QTRY_VERIFY_WITH_TIMEOUT(complete(s, 1), 60000);
            QCOMPARE(scalar(dir.path(), "SELECT COUNT(*) FROM samples"), 20);
            QCOMPARE(scalar(dir.path(), "SELECT COUNT(*) FROM events"), 2);
            QVERIFY(command(s, import({clip}, "cancelled")));
            auto newId = tasks(s).first().toObject()["id"].toString();
            QVERIFY(command(s, {{"action", "cancel"}, {"task", newId}}));
            QCOMPARE(state(s, newId), QString("Cancelled"));
        }
    }
    void killedProcessRecoversWithoutDuplicateSamples() {
        QTemporaryDir dir;
        QProcess child;
        child.setProcessChannelMode(QProcess::MergedChannels);
        child.start(QCoreApplication::applicationFilePath(), {"--analysis-crash-child", dir.path(), clip});
        QVERIFY(child.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(scalar(dir.path(), "SELECT COUNT(*) FROM samples") >= 1, 30000);
        child.kill();
        QVERIFY(child.waitForFinished());
        AnalysisService s(dir.path());
        s.setActor(17);
        const auto list = tasks(s);
        QCOMPARE(list.size(), 1);
        const auto row = list.first().toObject();
        QCOMPARE(row["state"].toString(), QString("Interrupted"));
        QVERIFY(command(s, {{"action", "resume"}, {"task", row["id"]}}));
        QVERIFY(command(s, {{"action", "start"}}));
        QTRY_VERIFY_WITH_TIMEOUT(complete(s, 1), 60000);
        QCOMPARE(scalar(dir.path(), "SELECT COUNT(*) FROM samples"), 20);
        QCOMPARE(scalar(dir.path(), "SELECT COUNT(*) FROM events"), 2);
    }
    void realtimeAndOfflineInferenceBothMakeProgress() {
        QTemporaryDir dir;
        AnalysisService s(dir.path());
        s.setActor(17);
        cv::VideoCapture input(clip.toStdString());
        cv::Mat frame;
        QVERIFY(input.read(frame));
        std::vector<std::future<bool>> live;
        for (int channel = 0; channel < 4; ++channel)
            live.emplace_back(std::async(std::launch::async, [frame] {
                DetectionWorker detector;
                if (!detector.configure(true, modelPath, .5, "cpu").isEmpty())
                    return false;
                for (int n = 0; n < 15; ++n)
                    if (!detector.detect(frame).error.isEmpty())
                        return false;
                return true;
            }));
        QVERIFY(command(s, import({clip})));
        QVERIFY(command(s, {{"action", "start"}}));
        QTRY_VERIFY_WITH_TIMEOUT(complete(s, 1), 60000);
        for (auto &future : live)
            QVERIFY(future.get());
        QCOMPARE(scalar(dir.path(), "SELECT COUNT(*) FROM events"), 2);
    }
    void batchesAreRoundRobinAndBadFileDoesNotBlock() {
        QTemporaryDir dir;
        AnalysisService s(dir.path());
        s.setActor(17);
        QVERIFY(command(s, import({"missing-A1", "missing-A2"}, "A")));
        QVERIFY(command(s, import({"missing-B1"}, "B")));
        QVERIFY(command(s, {{"action", "start"}}));
        QTRY_COMPARE_WITH_TIMEOUT(scalar(dir.path(), "SELECT COUNT(*) FROM tasks WHERE state='Failed'"), 3,
                                  10000);
        QCOMPARE(scalar(dir.path(), "SELECT t.seq FROM attempts a JOIN tasks t ON t.id=a.task ORDER BY "
                                    "a.started LIMIT 1 OFFSET 1"),
                 3);
    }
    void logoutRejectsStaleRepliesAndClearsPage() {
        QTemporaryDir dir;
        AnalysisService s(dir.path());
        s.setActor(17);
        QVERIFY(command(s, import({clip})));
        AnalysisPage page(&s);
        AppTheme::applyMain(&page);
        page.setDefaultModel(modelPath, .5);
        page.resize(1280, 800);
        page.setAccessEnabled(true);
        page.show();
        auto view = page.findChild<QTableView *>("analysisTasks");
        QVERIFY(view);
        QTRY_COMPARE_WITH_TIMEOUT(view->model()->rowCount(), 1, 10000);
        s.query({{"kind", "tasks"}});
        s.setActor(0);
        page.setAccessEnabled(false);
        QTest::qWait(100);
        QCOMPARE(view->model()->rowCount(), 0);
        s.setActor(17);
        page.setAccessEnabled(true);
        QTRY_COMPARE_WITH_TIMEOUT(view->model()->rowCount(), 1, 10000);
        const auto screenshot = qEnvironmentVariable("SMART_MONITOR_ANALYSIS_SCREENSHOT");
        if (!screenshot.isEmpty())
            QVERIFY(page.grab().save(screenshot));
    }
    void globalInferenceBudgetSerializesAcrossSessions() {
        std::atomic_int inFlight{0}, maximum{0};
        std::vector<std::future<void>> tasks;
        for (int i = 0; i < 8; ++i)
            tasks.emplace_back(std::async(std::launch::async, [&, i] {
                for (int n = 0; n < 4; ++n) {
                    InferenceBudget::Turn turn(i % 2);
                    const int current = ++inFlight;
                    maximum.store(qMax(maximum.load(), current));
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    --inFlight;
                }
            }));
        for (auto &t : tasks)
            t.get();
        QCOMPARE(maximum.load(), 1);
    }
};
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() == 4 && args[1] == "--analysis-crash-child") {
        cv::setNumThreads(4);
        modelPath = qEnvironmentVariable("SMART_MONITOR_TEST_MODEL");
        AnalysisService service(args[2]);
        service.setActor(17);
        service.command(import({args[3]}));
        service.command({{"action", "start"}});
        return app.exec();
    }
    LocalAnalysisTests test;
    return QTest::qExec(&test, argc, argv);
}
#include "tst_local_analysis.moc"
