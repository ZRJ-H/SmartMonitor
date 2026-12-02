#pragma once
#include <QJsonObject>
#include <QObject>
#include <QThread>
#include <atomic>
#include <memory>

class AnalysisWorker;
// GUI facade: only value messages cross the worker boundary. No SQL or decoder here.
class AnalysisService : public QObject {
    Q_OBJECT
  public:
    explicit AnalysisService(QString directory = {}, QObject *parent = nullptr);
    ~AnalysisService() override;
    void setActor(int actor);
    QString command(QJsonObject request);
    quint64 query(QJsonObject request);
    void setGpuEnabled(bool enabled);
    void setResourceUsage(double cpu, double gpu, double memory);
    void shutdown();
    bool stopped() const;
  signals:
    void commandFinished(QString id, bool ok, QString message);
    void resultReady(quint64 request, QJsonObject result);
    void changed();
    void warning(QString message);
    void shutdownFinished();

  private:
    QThread *thread_;
    AnalysisWorker *worker_;
    std::shared_ptr<std::atomic_bool> stop_;
    int actor_ = 0, pending_ = 0, queries_ = 0;
    quint64 request_ = 0, session_ = 0;
    bool closing_ = false;
};
