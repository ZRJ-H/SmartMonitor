#pragma once
#include <QJsonObject>
#include <QLockFile>
#include <QObject>
#include <QSqlDatabase>
#include <QTimer>
#include <atomic>
#include <memory>

class AnalysisWorker final : public QObject {
    Q_OBJECT
  public:
    AnalysisWorker(QString directory, std::shared_ptr<std::atomic_bool> stop);
    ~AnalysisWorker() override;
    void initialize();
    void command(const QJsonObject &request);
    void query(quint64 id, const QJsonObject &request);
    void setGpu(bool value) { gpu_ = value; }
    void resources(double cpu, double gpu, double memory);
  signals:
    void commandFinished(QString id, bool ok, QString message);
    void resultReady(quint64 id, QJsonObject result);
    void changed();
    void warning(QString message);
    void finished();

  private:
    struct Run;
    struct PlaybackCheck;
    QString directory_, connection_, error_, lastBatch_;
    QSqlDatabase db_;
    std::unique_ptr<QLockFile> lock_;
    std::unique_ptr<Run> run_;
    std::unique_ptr<PlaybackCheck> playback_;
    std::shared_ptr<std::atomic_bool> stop_;
    QTimer timer_;
    bool queue_ = false, gpu_ = false, throttled_ = false, done_ = false;
    int high_ = 0, low_ = 0;
    void tick();
    void schedule();
    void step();
    void finishRun(const QString &state, const QString &code, const QString &message);
    void shutdown();
    void beginHash(const QString &path, const QString &stage);
    void validated();
    void sample();
    void checkPlayback();
    void execute(const QString &sql, const QVariantList &args = {});
    QJsonArray rows(const QString &sql, const QVariantList &args = {});
    QJsonObject task(const QString &id);
    void log(const QString &id, const QString &code, const QString &message, int actor = 0);
    void state(const QString &id, const QString &value, const QString &code, const QString &message,
               int actor = 0);
};
