#include "analysisworker.h"
#include "../detectionworker.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QUuid>
#include <cmath>
#include <opencv2/videoio.hpp>
#include <stdexcept>

namespace {
void require(bool ok, const QString &message) {
    if (!ok)
        throw std::runtime_error(message.toUtf8().constData());
}
QString uuid() { return QUuid::createUuid().toString(QUuid::Id128); }
QString digest(const QByteArray &bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}
QString now() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
qint64 number(const QJsonObject &row, const char *key) { return row.value(key).toVariant().toLongLong(); }
QString text(const QJsonObject &row, const char *key) { return row.value(key).toString(); }
} // namespace
struct AnalysisWorker::Run {
    QString id, path, model, stage, sourceHash, modelHash, key, backend;
    QFile file;
    std::unique_ptr<QCryptographicHash> hash;
    qint64 size = 0, modified = 0, modelSize = 0, modelModified = 0;
    qint64 next = 0, sample = 0, active = -1, start = 0, positive = 0, previous = -1, decoded = 0,
           duration = 0;
    int interval = 500, gap = 3000;
    double threshold = .5;
    bool gpu = false;
    cv::VideoCapture capture;
    DetectionWorker detector;
};
struct AnalysisWorker::PlaybackCheck {
    quint64 request;
    QJsonObject response, event;
    QString hash;
    QFile file;
    QCryptographicHash digest{QCryptographicHash::Sha256};
};
AnalysisWorker::AnalysisWorker(QString directory, std::shared_ptr<std::atomic_bool> stop)
    : directory_(std::move(directory)), stop_(std::move(stop)) {
    timer_.setParent(this);
    timer_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, &AnalysisWorker::tick);
}
AnalysisWorker::~AnalysisWorker() { shutdown(); }
void AnalysisWorker::execute(const QString &sql, const QVariantList &args) {
    QSqlQuery q(db_);
    if (!q.prepare(sql))
        require(false, q.lastError().text());
    for (auto arg : args) {
        if (arg.metaType().id() == QMetaType::QString && arg.toString().isNull())
            arg = QStringLiteral("");
        q.addBindValue(arg);
    }
    if (!q.exec())
        require(false, q.lastError().text());
}
QJsonArray AnalysisWorker::rows(const QString &sql, const QVariantList &args) {
    QSqlQuery q(db_);
    if (!q.prepare(sql))
        require(false, q.lastError().text());
    for (auto arg : args) {
        if (arg.metaType().id() == QMetaType::QString && arg.toString().isNull())
            arg = QStringLiteral("");
        q.addBindValue(arg);
    }
    if (!q.exec())
        require(false, q.lastError().text());
    QJsonArray result;
    while (q.next()) {
        QJsonObject row;
        for (int i = 0; i < q.record().count(); ++i)
            row[q.record().fieldName(i)] = QJsonValue::fromVariant(q.value(i));
        result.append(row);
    }
    return result;
}
QJsonObject AnalysisWorker::task(const QString &id) {
    const auto list = rows("SELECT * FROM tasks WHERE id=?", {id});
    require(!list.isEmpty(), "任务不存在");
    return list.first().toObject();
}
void AnalysisWorker::log(const QString &id, const QString &code, const QString &message, int actor) {
    execute("INSERT INTO logs(task,batch,attempt,actor,time,code,message) SELECT id,batch,attempt,?,?,?,? "
            "FROM tasks WHERE id=?",
            {actor, now(), code, message, id});
}
void AnalysisWorker::state(const QString &id, const QString &value, const QString &code,
                           const QString &message, int actor) {
    execute("UPDATE tasks SET state=?,revision=revision+1,error=? WHERE id=?",
            {value, value == "Failed" ? message : QString(), id});
    log(id, code, message, actor);
}
void AnalysisWorker::initialize() {
    try {
        require(QDir().mkpath(directory_), "无法创建视频分析目录");
        lock_ = std::make_unique<QLockFile>(QDir(directory_).filePath("analysis.lock"));
        lock_->setStaleLockTime(0);
        require(lock_->tryLock(), "视频分析目录已被其他进程占用");
        connection_ = "analysis-" + uuid();
        db_ = QSqlDatabase::addDatabase("QSQLITE", connection_);
        db_.setDatabaseName(QDir(directory_).filePath("analysis.sqlite"));
        require(db_.open(), db_.lastError().text());
        const auto version = rows("PRAGMA user_version").first().toObject().value("user_version").toInt();
        require(version <= 1, "独立分析库版本高于当前程序，请使用新版程序");
        execute("PRAGMA foreign_keys=ON");
        execute("PRAGMA journal_mode=WAL");
        execute("PRAGMA busy_timeout=1000");
        require(db_.transaction(), db_.lastError().text());
        execute("CREATE TABLE IF NOT EXISTS batches(id TEXT PRIMARY KEY,name TEXT NOT NULL,actor INTEGER NOT "
                "NULL,created TEXT NOT NULL)");
        execute("CREATE TABLE IF NOT EXISTS tasks(seq INTEGER PRIMARY KEY AUTOINCREMENT,id TEXT UNIQUE NOT "
                "NULL,batch TEXT NOT NULL REFERENCES batches(id),path TEXT NOT NULL,model TEXT NOT "
                "NULL,threshold REAL NOT NULL,interval_ms INTEGER NOT NULL,gap_ms INTEGER NOT NULL,state "
                "TEXT NOT NULL,analysis TEXT NOT NULL DEFAULT '',attempt INTEGER NOT NULL DEFAULT 0,revision "
                "INTEGER NOT NULL DEFAULT 0,error TEXT NOT NULL DEFAULT '',backend TEXT NOT NULL DEFAULT "
                "'',created TEXT NOT NULL)");
        execute("CREATE INDEX IF NOT EXISTS task_queue ON tasks(state,batch,seq)");
        execute("CREATE TABLE IF NOT EXISTS results(id TEXT PRIMARY KEY,source_hash TEXT NOT NULL,model_hash "
                "TEXT NOT NULL,profile TEXT NOT NULL,status TEXT NOT NULL,duration INTEGER NOT NULL DEFAULT "
                "0,next_ms INTEGER NOT NULL DEFAULT 0,sample INTEGER NOT NULL DEFAULT 0,active INTEGER NOT "
                "NULL DEFAULT -1,start INTEGER NOT NULL DEFAULT 0,positive INTEGER NOT NULL DEFAULT 0)");
        execute("CREATE TABLE IF NOT EXISTS samples(analysis TEXT NOT NULL REFERENCES results(id),sample "
                "INTEGER NOT NULL,pts INTEGER NOT NULL,PRIMARY KEY(analysis,sample))");
        execute("CREATE TABLE IF NOT EXISTS events(id TEXT PRIMARY KEY,analysis TEXT NOT NULL REFERENCES "
                "results(id),start_ms INTEGER NOT NULL,end_ms INTEGER NOT NULL,confidence REAL NOT "
                "NULL,image TEXT NOT NULL,closed INTEGER NOT NULL DEFAULT 0)");
        execute("CREATE INDEX IF NOT EXISTS event_result ON events(analysis,start_ms)");
        execute("CREATE TABLE IF NOT EXISTS attempts(task TEXT NOT NULL REFERENCES tasks(id),attempt INTEGER "
                "NOT NULL,started TEXT NOT NULL,ended TEXT,status TEXT NOT NULL,backend TEXT,PRIMARY "
                "KEY(task,attempt))");
        execute("CREATE TABLE IF NOT EXISTS logs(id INTEGER PRIMARY KEY AUTOINCREMENT,task TEXT NOT "
                "NULL,batch TEXT NOT NULL,attempt INTEGER NOT NULL,actor INTEGER NOT NULL,time TEXT NOT "
                "NULL,code TEXT NOT NULL,message TEXT NOT NULL)");
        execute("CREATE INDEX IF NOT EXISTS log_task ON logs(task,id)");
        execute("CREATE INDEX IF NOT EXISTS log_batch ON logs(batch,id)");
        execute("CREATE TABLE IF NOT EXISTS commands(id TEXT PRIMARY KEY,action TEXT NOT NULL,actor INTEGER "
                "NOT NULL,time TEXT NOT NULL)");
        for (const auto &value : rows("SELECT id FROM tasks WHERE state IN ('Running','Validating')")) {
            const QString id = text(value.toObject(), "id");
            state(id, "Interrupted", "TASK_INTERRUPTED", "上次运行未收尾，等待用户恢复");
            execute("UPDATE attempts SET status='Interrupted',ended=? WHERE task=? AND ended IS NULL",
                    {now(), id});
        }
        execute("PRAGMA user_version=1");
        require(db_.commit(), db_.lastError().text());
    } catch (const std::exception &e) {
        db_.rollback();
        error_ = QString::fromUtf8(e.what());
        emit warning(error_);
    }
    timer_.start(0);
}
void AnalysisWorker::command(const QJsonObject &request) {
    const QString commandId = text(request, "id"), action = text(request, "action");
    const int actor = request.value("actor").toInt();
    try {
        require(!stop_->load() && error_.isEmpty(), error_.isEmpty() ? "分析服务正在停止" : error_);
        if (!rows("SELECT id FROM commands WHERE id=?", {commandId}).isEmpty()) {
            emit commandFinished(commandId, true, "命令已处理");
            return;
        }
        require(db_.transaction(), db_.lastError().text());
        QString stopId;
        if (action == "import") {
            const auto paths = request.value("paths").toArray();
            require(!paths.isEmpty() && paths.size() <= 100, "每批请选择 1 到 100 个视频");
            const int count =
                rows("SELECT COUNT(*) AS n FROM tasks WHERE state NOT IN ('Completed','Failed','Cancelled')")
                    .first()
                    .toObject()["n"]
                    .toInt();
            require(count + paths.size() <= 500, "未结束任务已达到 500 个上限");
            const double threshold = request.value("threshold").toDouble(.5);
            const int interval = request.value("interval").toInt(500), gap = request.value("gap").toInt(3000);
            require(std::isfinite(threshold) && threshold > 0 && threshold <= 1 && interval >= 100 &&
                        interval <= 10000 && gap >= interval && gap <= 60000,
                    "分析参数无效");
            const QString model = text(request, "model");
            require(!model.trimmed().isEmpty(), "请选择 ONNX 模型");
            const QString batch = uuid(), name = request.value("name").toString("视频批次").left(200);
            execute("INSERT INTO batches VALUES(?,?,?,?)", {batch, name, actor, now()});
            for (const auto &path : paths) {
                const QString id = uuid();
                execute("INSERT INTO tasks(id,batch,path,model,threshold,interval_ms,gap_ms,state,created) "
                        "VALUES(?,?,?,?,?,?,?,'Queued',?)",
                        {id, batch, QFileInfo(path.toString()).absoluteFilePath(),
                         QFileInfo(model).absoluteFilePath(), threshold, interval, gap, now()});
                log(id, "IMPORT_ACCEPTED", "已加入批次，等待分析", actor);
            }
        } else if (action == "start" || action == "stopQueue") {
            // Queue state is intentionally session-only: restart always requires an explicit start.
        } else {
            require(action == "pause" || action == "resume" || action == "cancel" || action == "retry" ||
                        action == "relocate",
                    "不支持的命令");
            QJsonArray selected;
            if (!text(request, "batch").isEmpty())
                selected = rows("SELECT id FROM tasks WHERE batch=?", {text(request, "batch")});
            else
                selected.append(QJsonObject{{"id", text(request, "task")}});
            require(!selected.isEmpty(), "未选择任务");
            for (const auto &v : selected) {
                const QString id = text(v.toObject(), "id");
                const auto row = task(id);
                const QString current = text(row, "state");
                if (request.contains("revision"))
                    require(number(row, "revision") == number(request, "revision"),
                            "任务状态已变化，请刷新后重试");
                QString target;
                if (action == "pause" &&
                    (current == "Queued" || current == "Running" || current == "Validating"))
                    target = "Paused";
                if (action == "cancel" && current != "Completed" && current != "Cancelled")
                    target = "Cancelled";
                if (action == "resume" && (current == "Paused" || current == "Interrupted"))
                    target = "Queued";
                if (action == "retry" && current == "Failed")
                    target = "Queued";
                if (action == "relocate") {
                    require(current != "Running" && current != "Validating", "请先暂停任务再重定位原视频");
                    require(!text(request, "path").isEmpty(), "请选择原视频路径");
                    // Keep the original analysis identity: next run/playback must verify content.
                    execute("UPDATE tasks SET path=?,revision=revision+1 WHERE id=?",
                            {QFileInfo(text(request, "path")).absoluteFilePath(), id});
                    log(id, "SOURCE_RELOCATED", "更新源路径；再次分析和回放前校验内容", actor);
                }
                if (!target.isEmpty()) {
                    state(id, target, "TASK_" + target.toUpper(), "用户请求：" + action, actor);
                    if (run_ && run_->id == id) {
                        stopId = id;
                        execute("UPDATE attempts SET status=?,ended=? WHERE task=? AND attempt=?",
                                {target, now(), id, number(row, "attempt")});
                    }
                }
            }
        }
        execute("INSERT INTO commands VALUES(?,?,?,?)", {commandId, action, actor, now()});
        require(db_.commit(), db_.lastError().text());
        if (!stopId.isEmpty())
            run_.reset(); // Commands run only between committed samples.
        if (action == "start")
            queue_ = true;
        if (action == "stopQueue")
            queue_ = false;
        emit commandFinished(commandId, true, "已处理");
        emit changed();
    } catch (const std::exception &e) {
        db_.rollback();
        emit commandFinished(commandId, false, QString::fromUtf8(e.what()));
    }
}
void AnalysisWorker::query(quint64 id, const QJsonObject &request) {
    QJsonObject response{{"session", request.value("session")}, {"kind", request.value("kind")}};
    try {
        require(error_.isEmpty(), error_);
        const QString kind = text(request, "kind");
        int page = qMax(0, request.value("page").toInt());
        if (kind == "tasks") {
            const QString filter = text(request, "filter"), status = text(request, "state"),
                          batch = text(request, "batch");
            if (!text(request, "focus").isEmpty()) {
                task(text(request, "focus"));
                page = rows("SELECT COUNT(*) AS n FROM tasks WHERE seq>(SELECT seq FROM tasks WHERE id=?)",
                            {text(request, "focus")})
                           .first()
                           .toObject()["n"]
                           .toInt() /
                       50;
            }
            response["page"] = page;
            const QVariantList args{filter, filter, filter, status, status, batch, batch};
            const QString where = " WHERE (?='' OR instr(t.path,?)>0 OR instr(b.name,?)>0) AND (?='' OR "
                                  "t.state=?) AND (?='' OR t.batch=?)";
            response["total"] =
                rows("SELECT COUNT(*) AS n FROM tasks t JOIN batches b ON b.id=t.batch" + where, args)
                    .first()
                    .toObject()["n"];
            auto paging = args;
            paging << page * 50;
            response["rows"] =
                rows("SELECT t.*,b.name AS batch_name,r.duration,r.next_ms,r.sample,(SELECT COUNT(*) FROM "
                     "events e WHERE e.analysis=t.analysis) AS event_count FROM tasks t JOIN batches b ON "
                     "b.id=t.batch LEFT JOIN results r ON r.id=t.analysis" +
                         where + " ORDER BY t.seq DESC LIMIT 50 OFFSET ?",
                     paging);
            response["batches"] = rows(
                "SELECT b.id,b.name,COUNT(t.id) AS total,SUM(t.state='Completed') AS "
                "completed,SUM(t.state='Failed') AS failed,SUM(t.state='Cancelled') AS cancelled FROM "
                "batches b JOIN tasks t ON t.batch=b.id GROUP BY b.id ORDER BY b.created DESC LIMIT 500");
            response["queue"] = queue_;
            response["throttled"] = throttled_;
        } else if (kind == "events") {
            const auto t = task(text(request, "task"));
            response["task"] = t;
            response["rows"] =
                rows("SELECT * FROM events WHERE analysis=? ORDER BY start_ms LIMIT 50 OFFSET ?",
                     {text(t, "analysis"), page * 50});
            response["total"] =
                rows("SELECT COUNT(*) AS n FROM events WHERE analysis=?", {text(t, "analysis")})
                    .first()
                    .toObject()["n"];
        } else if (kind == "logs") {
            const QVariantList args{text(request, "task"),  text(request, "task"),   text(request, "batch"),
                                    text(request, "batch"), text(request, "filter"), text(request, "filter"),
                                    text(request, "filter")};
            const QString where = " WHERE (?='' OR task=?) AND (?='' OR batch=?) AND (?='' OR "
                                  "instr(code,?)>0 OR instr(message,?)>0)";
            response["total"] = rows("SELECT COUNT(*) AS n FROM logs" + where, args).first().toObject()["n"];
            auto paging = args;
            paging << page * 100;
            response["rows"] =
                rows("SELECT * FROM logs" + where + " ORDER BY id DESC LIMIT 100 OFFSET ?", paging);
        } else if (kind == "play") {
            const auto t = task(text(request, "task"));
            QJsonArray found;
            if (text(request, "event").isEmpty()) {
                found = rows("SELECT source_hash FROM results WHERE id=?", {text(t, "analysis")});
                if (found.isEmpty())
                    found.append(QJsonObject{});
            } else {
                found = rows("SELECT e.*,r.source_hash FROM events e JOIN results r ON "
                             "r.id=e.analysis WHERE e.id=? AND e.analysis=?",
                             {text(request, "event"), text(t, "analysis")});
                require(!found.isEmpty(), "事件不属于当前任务");
            }
            auto check = std::make_unique<PlaybackCheck>();
            check->request = id;
            check->response = response;
            check->event = found.first().toObject();
            check->event["path"] = t["path"];
            check->hash = text(check->event, "source_hash");
            check->file.setFileName(text(t, "path"));
            require(check->file.open(QIODevice::ReadOnly), "原视频无法读取，请重定位原视频");
            if (playback_) {
                playback_->response["error"] = "已取消旧回放校验";
                emit resultReady(playback_->request, playback_->response);
            }
            playback_ = std::move(check);
            return;
        } else
            require(false, "不支持的查询");
    } catch (const std::exception &e) {
        response["error"] = QString::fromUtf8(e.what());
    }
    emit resultReady(id, response);
}
void AnalysisWorker::resources(double cpu, double gpu, double memory) {
    const bool high = cpu >= 90 || gpu >= 95 || memory >= 80;
    if (high) {
        ++high_;
        low_ = 0;
    } else {
        high_ = 0;
        if (cpu >= 0 && memory >= 0 && cpu < 70 && memory < 65 && (gpu < 0 || gpu < 80))
            ++low_;
        else
            low_ = 0;
    }
    const bool next = throttled_ ? low_ < 5 : high_ >= 3;
    if (next != throttled_) {
        throttled_ = next;
        try {
            if (run_)
                log(run_->id, next ? "RESOURCE_THROTTLED" : "RESOURCE_RESUMED",
                    next ? "为实时监控让出资源，暂缓分析" : "资源恢复，继续分析");
        } catch (const std::exception &e) {
            error_ = QString::fromUtf8(e.what());
            queue_ = false;
            emit warning(error_);
        }
        emit changed();
    }
}
void AnalysisWorker::schedule() {
    const auto candidates =
        rows("SELECT batch FROM tasks WHERE state='Queued' GROUP BY batch ORDER BY MIN(seq)");
    if (candidates.isEmpty())
        return;
    int at = 0;
    for (int i = 0; i < candidates.size(); ++i)
        if (text(candidates[i].toObject(), "batch") == lastBatch_)
            at = (i + 1) % candidates.size();
    lastBatch_ = text(candidates[at].toObject(), "batch");
    const auto row =
        rows("SELECT * FROM tasks WHERE state='Queued' AND batch=? ORDER BY seq LIMIT 1", {lastBatch_})
            .first()
            .toObject();
    auto run = std::make_unique<Run>();
    run->id = text(row, "id");
    run->path = text(row, "path");
    run->model = text(row, "model");
    run->threshold = row["threshold"].toDouble();
    run->interval = row["interval_ms"].toInt();
    run->gap = row["gap_ms"].toInt();
    require(db_.transaction(), db_.lastError().text());
    execute("UPDATE tasks SET attempt=attempt+1 WHERE id=?", {run->id});
    state(run->id, "Validating", "TASK_STARTED", "校验源文件与模型");
    execute("INSERT INTO attempts(task,attempt,started,status) SELECT id,attempt,?,'Validating' FROM tasks "
            "WHERE id=?",
            {now(), run->id});
    require(db_.commit(), db_.lastError().text());
    run_ = std::move(run);
    emit changed();
    beginHash(run_->path, "source");
}
void AnalysisWorker::beginHash(const QString &path, const QString &stage) {
    auto &r = *run_;
    r.file.close();
    r.file.setFileName(path);
    require(r.file.open(QIODevice::ReadOnly), "SOURCE_OR_MODEL_MISSING：无法读取源文件或模型");
    r.hash = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
    r.stage = stage;
    const QFileInfo info(path);
    if (stage == "source") {
        r.size = info.size();
        r.modified = info.lastModified().toMSecsSinceEpoch();
    }
    if (stage == "model") {
        r.modelSize = info.size();
        r.modelModified = info.lastModified().toMSecsSinceEpoch();
    }
}
void AnalysisWorker::validated() {
    auto &r = *run_;
    const QString profile = DetectionWorker::analysisProfile() + "|independent-v1|" +
                            QString::number(r.threshold, 'g', 17) + "|" + QString::number(r.interval) + "|" +
                            QString::number(r.gap);
    r.key = digest((r.sourceHash + "|" + r.modelHash + "|" + profile).toUtf8());
    const auto t = task(r.id);
    require(text(t, "analysis").isEmpty() || text(t, "analysis") == r.key,
            "SOURCE_CHANGED：源文件或模型内容已改变，请作为新任务导入");
    execute(
        "INSERT OR IGNORE INTO results(id,source_hash,model_hash,profile,status) VALUES(?,?,?,?,'partial')",
        {r.key, r.sourceHash, r.modelHash, profile});
    execute("UPDATE tasks SET analysis=? WHERE id=?", {r.key, r.id});
    const auto saved = rows("SELECT * FROM results WHERE id=?", {r.key}).first().toObject();
    for (const auto &v : rows("SELECT image FROM events WHERE analysis=?", {r.key}))
        require(QImageReader(text(v.toObject(), "image")).canRead(),
                "SCREENSHOT_MISSING：已有截图缺失或损坏，结果不完整");
    if (text(saved, "status") == "complete") {
        finishRun("Completed", "CACHE_REUSED", "复用经内容校验的完整结果");
        return;
    }
    r.next = number(saved, "next_ms");
    r.sample = number(saved, "sample");
    r.active = number(saved, "active");
    r.start = number(saved, "start");
    r.positive = number(saved, "positive");
    r.gpu = gpu_;
    const QString error =
        r.detector.configure(true, r.model, r.threshold, r.gpu ? "auto" : "cpu", r.modelHash);
    require(error.isEmpty(), "MODEL_LOAD_FAILED：" + error);
    require(r.capture.open(r.path.toStdString(), cv::CAP_FFMPEG, {cv::CAP_PROP_N_THREADS, 2}),
            "DECODE_FAILED：无法打开视频");
    const double width = r.capture.get(cv::CAP_PROP_FRAME_WIDTH),
                 height = r.capture.get(cv::CAP_PROP_FRAME_HEIGHT);
    require(width > 0 && height > 0 && width * height <= 16777216,
            "FRAME_LIMIT：视频分辨率超过 1600 万像素限制");
    const double fps = r.capture.get(cv::CAP_PROP_FPS), count = r.capture.get(cv::CAP_PROP_FRAME_COUNT);
    r.duration =
        std::isfinite(fps) && fps > 0 && std::isfinite(count) && count > 0 ? qRound64(count * 1000 / fps) : 0;
    r.backend = r.detector.backend();
    r.stage = "run";
    require(db_.transaction(), db_.lastError().text());
    execute("UPDATE tasks SET backend=? WHERE id=?", {r.backend, r.id});
    execute("UPDATE results SET duration=? WHERE id=?", {r.duration, r.key});
    state(r.id, "Running", "ANALYSIS_RUNNING",
          r.next > 0 ? "从源头解码，恢复到已提交检查点" : "开始按源时间采样分析");
    log(r.id, "BACKEND_SELECTED", r.backend);
    execute("UPDATE attempts SET status='Running',backend=? WHERE task=? AND ended IS NULL",
            {r.backend, r.id});
    require(db_.commit(), db_.lastError().text());
    emit changed();
}
void AnalysisWorker::step() {
    auto &r = *run_;
    if (r.stage == "run") {
        sample();
        return;
    }
    const auto bytes = r.file.read(1024 * 1024);
    require(!bytes.isEmpty() || r.file.atEnd(), "HASH_READ_FAILED：读取失败");
    r.hash->addData(bytes);
    if (!r.file.atEnd())
        return;
    const QString hash = QString::fromLatin1(r.hash->result().toHex());
    r.file.close();
    if (r.stage == "source") {
        const QFileInfo info(r.path);
        require(info.size() == r.size && info.lastModified().toMSecsSinceEpoch() == r.modified,
                "SOURCE_CHANGED：散列期间原视频发生改变");
        r.sourceHash = hash;
        beginHash(r.model, "model");
    } else if (r.stage == "model") {
        const QFileInfo info(r.model);
        require(info.size() == r.modelSize && info.lastModified().toMSecsSinceEpoch() == r.modelModified,
                "MODEL_CHANGED：散列期间模型发生改变");
        r.modelHash = hash;
        validated();
    } else if (r.stage == "finalsource") {
        require(hash == r.sourceHash, "SOURCE_CHANGED：分析期间源内容改变");
        beginHash(r.model, "finalmodel");
    } else {
        require(hash == r.modelHash, "MODEL_CHANGED：分析期间模型内容改变");
        for (const auto &v : rows("SELECT image FROM events WHERE analysis=?", {r.key}))
            require(QImageReader(text(v.toObject(), "image")).canRead(), "SCREENSHOT_MISSING：截图不完整");
        require(db_.transaction(), db_.lastError().text());
        execute("UPDATE results SET status='complete',active=-1 WHERE id=?", {r.key});
        execute("UPDATE events SET closed=1 WHERE analysis=?", {r.key});
        state(r.id, "Completed", "TASK_COMPLETED", "完整解码及源文件、模型、截图复核通过");
        execute("UPDATE attempts SET status='Completed',ended=? WHERE task=? AND ended IS NULL",
                {now(), r.id});
        require(db_.commit(), db_.lastError().text());
        run_.reset();
        emit changed();
    }
}
void AnalysisWorker::sample() {
    auto &r = *run_;
    const QFileInfo file(r.path), model(r.model);
    require(file.exists() && file.size() == r.size && file.lastModified().toMSecsSinceEpoch() == r.modified,
            "SOURCE_CHANGED：原视频发生改变");
    require(model.exists() && model.size() == r.modelSize &&
                model.lastModified().toMSecsSinceEpoch() == r.modelModified,
            "MODEL_CHANGED：模型发生改变");
    if (r.gpu != gpu_) {
        const QString e =
            r.detector.configure(true, r.model, r.threshold, gpu_ ? "auto" : "cpu", r.modelHash);
        require(e.isEmpty(), e);
        r.gpu = gpu_;
    }
    cv::Mat frame;
    bool sampled = false, eof = false;
    qint64 pts = 0;
    for (int i = 0; i < 12 && !stop_->load(); ++i) {
        if (!r.capture.read(frame)) {
            eof = true;
            break;
        }
        ++r.decoded;
        require(frame.total() <= 16777216, "FRAME_LIMIT：解码后图像超过内存预算");
        const double ms = r.capture.get(cv::CAP_PROP_POS_MSEC);
        require(std::isfinite(ms) && ms >= 0, "PTS_INVALID：源时间戳无效");
        pts = qRound64(ms);
        require(r.previous < 0 || pts > r.previous, "PTS_INVALID：源时间戳未递增");
        r.previous = pts;
        if (pts >= r.next) {
            sampled = true;
            break;
        }
    }
    if (stop_->load())
        return;
    if (eof) {
        const double count = r.capture.get(cv::CAP_PROP_FRAME_COUNT);
        require(r.decoded > 0 && (!std::isfinite(count) || count <= 0 || r.decoded >= qRound64(count)),
                "DECODE_FAILED：视频未完整解码");
        r.capture.release();
        r.detector.configure(false, {}, .5);
        beginHash(r.path, "finalsource");
        return;
    }
    if (!sampled)
        return;
    const auto detection = r.detector.detect(frame, true);
    require(detection.error.isEmpty(), "INFERENCE_FAILED：" + detection.error);
    if (stop_->load())
        return;
    qint64 active = r.active, start = r.start, positive = r.positive;
    bool opened = false, closed = false;
    if (active >= 0 && pts - positive > r.gap) {
        closed = true;
        active = -1;
    }
    if (detection.found && active < 0) {
        active = r.sample;
        start = pts;
        opened = true;
    }
    const QString event = digest((r.key + ":" + QString::number(active)).toUtf8());
    const QString image = QDir(directory_).filePath("screenshots/" + event + ".jpg");
    // Deterministic name + atomic file replacement. A crash before SQL leaves an
    // unreferenced file, which the same sample safely replaces on recovery.
    if (opened) {
        require(QDir().mkpath(QFileInfo(image).absolutePath()), "SCREENSHOT_WRITE_FAILED：不能创建截图目录");
        QSaveFile out(image);
        require(out.open(QIODevice::WriteOnly), out.errorString());
        QImage view(frame.data, frame.cols, frame.rows, qsizetype(frame.step), QImage::Format_BGR888);
        require(view.save(&out, "JPG", 90) && out.commit(), "SCREENSHOT_WRITE_FAILED：截图保存失败");
    }
    require(db_.transaction(), db_.lastError().text());
    execute("INSERT INTO samples VALUES(?,?,?)", {r.key, r.sample, pts});
    if (closed) {
        execute("UPDATE events SET closed=1 WHERE id=?",
                {digest((r.key + ":" + QString::number(r.active)).toUtf8())});
        log(r.id, "EVENT_CLOSED", "事件结束于源时间 " + QString::number(r.positive) + " ms");
    }
    if (detection.found) {
        positive = pts;
        execute("INSERT INTO events(id,analysis,start_ms,end_ms,confidence,image) VALUES(?,?,?,?,?,?) ON "
                "CONFLICT(id) DO UPDATE SET "
                "end_ms=excluded.end_ms,confidence=MAX(confidence,excluded.confidence)",
                {event, r.key, start, positive, detection.confidence, image});
        if (opened)
            log(r.id, "EVENT_OPENED", "事件开始于源时间 " + QString::number(pts) + " ms");
    }
    const qint64 next = (pts / r.interval + 1) * r.interval;
    execute("UPDATE results SET next_ms=?,sample=?,active=?,start=?,positive=? WHERE id=?",
            {next, r.sample + 1, active, start, positive, r.key});
    if (r.backend != detection.backend) {
        log(r.id, "BACKEND_SWITCHED", detection.backend);
        execute("UPDATE tasks SET backend=? WHERE id=?", {detection.backend, r.id});
        execute("UPDATE attempts SET backend=? WHERE task=? AND ended IS NULL", {detection.backend, r.id});
    }
    require(db_.commit(), db_.lastError().text());
    r.next = next;
    ++r.sample;
    r.active = active;
    r.start = start;
    r.positive = positive;
    r.backend = detection.backend;
}
void AnalysisWorker::finishRun(const QString &value, const QString &code, const QString &message) {
    if (!run_)
        return;
    require(db_.transaction(), db_.lastError().text());
    state(run_->id, value, code, message);
    execute("UPDATE attempts SET status=?,ended=? WHERE task=? AND ended IS NULL", {value, now(), run_->id});
    require(db_.commit(), db_.lastError().text());
    run_.reset();
    emit changed();
}
void AnalysisWorker::checkPlayback() {
    if (!playback_)
        return;
    auto &p = *playback_;
    const auto bytes = p.file.read(1024 * 1024);
    if (bytes.isEmpty() && !p.file.atEnd())
        p.response["error"] = "原视频读取失败";
    else
        p.digest.addData(bytes);
    if (p.file.atEnd() || p.response.contains("error")) {
        if (!p.hash.isEmpty() && QString::fromLatin1(p.digest.result().toHex()) != p.hash)
            p.response["error"] = "原视频内容不匹配，不能使用旧事件定位";
        p.response["event"] = p.event;
        emit resultReady(p.request, p.response);
        playback_.reset();
    }
}
void AnalysisWorker::tick() {
    if (stop_->load()) {
        shutdown();
        return;
    }
    try {
        if (error_.isEmpty()) {
            checkPlayback();
            if (!throttled_) {
                if (!run_ && queue_)
                    schedule();
                if (run_)
                    step();
            }
        }
    } catch (const std::exception &e) {
        db_.rollback();
        const QString message = QString::fromUtf8(e.what());
        try {
            if (run_)
                finishRun("Failed", "TASK_FAILED", message);
            else
                throw;
        } catch (...) {
            error_ = "分析存储不可用，已停止派发：" + message;
            run_.reset();
            queue_ = false;
            emit warning(error_);
        }
    }
    timer_.start(run_ || playback_ ? 1 : 100);
}
void AnalysisWorker::shutdown() {
    if (done_)
        return;
    done_ = true;
    timer_.stop();
    try {
        if (run_)
            finishRun("Interrupted", "TASK_INTERRUPTED", "应用关闭，已保留检查点，等待用户恢复");
    } catch (const std::exception &e) {
        db_.rollback();
        emit warning(QString::fromUtf8(e.what()));
    }
    run_.reset();
    playback_.reset();
    db_.close();
    db_ = QSqlDatabase();
    if (!connection_.isEmpty())
        QSqlDatabase::removeDatabase(connection_);
    lock_.reset();
    emit finished();
}
