#include "analysisservice.h"
#include "analysisworker.h"
#include <QDir>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>

AnalysisService::AnalysisService(QString directory, QObject *parent)
    : QObject(parent), thread_(new QThread(this)), stop_(std::make_shared<std::atomic_bool>(false)) {
    setObjectName("analysisController");
    if (directory.isEmpty())
        directory =
            qEnvironmentVariable("SMART_MONITOR_ANALYSIS_DIR",
                                 QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
                                     .filePath("video-analysis"));
    worker_ = new AnalysisWorker(directory, stop_);
    thread_->setObjectName("videoAnalysisThread");
    worker_->moveToThread(thread_);
    connect(thread_, &QThread::started, worker_, &AnalysisWorker::initialize);
    connect(thread_, &QThread::finished, worker_, &QObject::deleteLater);
    connect(worker_, &AnalysisWorker::finished, thread_, &QThread::quit, Qt::DirectConnection);
    connect(thread_, &QThread::finished, this, &AnalysisService::shutdownFinished);
    connect(worker_, &AnalysisWorker::changed, this, [this] {
        if (actor_ > 0)
            emit changed();
    });
    connect(worker_, &AnalysisWorker::warning, this, &AnalysisService::warning);
    connect(worker_, &AnalysisWorker::commandFinished, this, [this](QString id, bool ok, QString message) {
        pending_ = qMax(0, pending_ - 1);
        emit commandFinished(id, ok, message);
    });
    connect(worker_, &AnalysisWorker::resultReady, this, [this](quint64 id, QJsonObject result) {
        queries_ = qMax(0, queries_ - 1);
        if (actor_ > 0 && result.value("session").toVariant().toULongLong() == session_)
            emit resultReady(id, result);
    });
    thread_->start();
}
AnalysisService::~AnalysisService() {
    shutdown();
    thread_->wait();
}
void AnalysisService::setActor(int actor) {
    actor_ = actor;
    ++session_;
}
QString AnalysisService::command(QJsonObject request) {
    const QString id = request.value("id").toString(QUuid::createUuid().toString(QUuid::Id128));
    if (actor_ <= 0 || closing_ || pending_ >= 128) {
        emit commandFinished(id, false, actor_ <= 0 ? "请先登录" : "服务停止中或命令队列已满");
        return id;
    }
    request["id"] = id;
    request["actor"] = actor_;
    ++pending_;
    QMetaObject::invokeMethod(worker_, [w = worker_, request] { w->command(request); }, Qt::QueuedConnection);
    return id;
}
quint64 AnalysisService::query(QJsonObject request) {
    const auto id = ++request_;
    request["session"] = qint64(session_);
    if (actor_ > 0 && !closing_) {
        if (queries_ >= 32) {
            const auto epoch = session_;
            QTimer::singleShot(0, this, [this, id, epoch] {
                if (actor_ > 0 && session_ == epoch)
                    emit resultReady(id, {{"error", "查询队列已满，请稍后重试"}});
            });
        } else {
            ++queries_;
            QMetaObject::invokeMethod(
                worker_, [w = worker_, id, request] { w->query(id, request); }, Qt::QueuedConnection);
        }
    }
    return id;
}
void AnalysisService::setGpuEnabled(bool enabled) {
    if (!closing_)
        QMetaObject::invokeMethod(
            worker_, [w = worker_, enabled] { w->setGpu(enabled); }, Qt::QueuedConnection);
}
void AnalysisService::setResourceUsage(double cpu, double gpu, double memory) {
    if (!closing_)
        QMetaObject::invokeMethod(
            worker_, [w = worker_, cpu, gpu, memory] { w->resources(cpu, gpu, memory); },
            Qt::QueuedConnection);
}
void AnalysisService::shutdown() {
    if (!closing_) {
        closing_ = true;
        stop_->store(true);
    }
}
bool AnalysisService::stopped() const { return !thread_->isRunning(); }
