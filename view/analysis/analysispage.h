#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QWidget>
class AnalysisService;
class QTableView;
class QStandardItemModel;
class QLineEdit;
class QComboBox;
class QDoubleSpinBox;
class QSpinBox;
class QCheckBox;
class QLabel;
class QMediaPlayer;
class QSlider;
class QPushButton;

class AnalysisLogView : public QWidget {
    Q_OBJECT
  public:
    AnalysisLogView(AnalysisService *service, QWidget *parent = nullptr);
    void setTask(const QString &id);
    void clearSession();
    void refresh();
  signals:
    void taskRequested(QString id);

  private:
    AnalysisService *service_;
    QLineEdit *task_, *batch_, *filter_;
    QTableView *table_;
    QStandardItemModel *model_;
    QLabel *status_;
    QJsonArray rows_;
    quint64 request_ = 0;
    int page_ = 0;
};

class AnalysisPlaybackView : public QWidget {
    Q_OBJECT
  public:
    explicit AnalysisPlaybackView(QWidget *parent = nullptr);
    void play(const QString &path, qint64 offset);
    void reset();
    void validating();
  signals:
    void stopped();

  private:
    QMediaPlayer *player_;
    QSlider *slider_;
    QPushButton *play_, *pause_;
    QLabel *status_;
    qint64 offset_ = -1;
    void controls();
};

class AnalysisPage : public QWidget {
    Q_OBJECT
  public:
    explicit AnalysisPage(AnalysisService *service, QWidget *parent = nullptr);
    void setAccessEnabled(bool allowed);
    void setDefaultModel(const QString &path, double threshold);
    void setGpuPreference(bool enabled);
    void setResourceUsage(double cpu, double gpu, double memory);
    void focusTask(const QString &id);
  signals:
    void gpuToggleRequested(bool enabled);

  private:
    AnalysisService *service_;
    QLineEdit *modelPath_, *filter_;
    QDoubleSpinBox *threshold_;
    QSpinBox *interval_;
    QComboBox *states_, *batches_;
    QCheckBox *gpu_, *wholeBatch_;
    QLabel *status_, *resources_, *details_;
    QTableView *tasks_, *events_;
    QStandardItemModel *taskModel_, *eventModel_;
    AnalysisPlaybackView *player_;
    AnalysisLogView *logs_;
    QJsonArray taskRows_, eventRows_;
    QString selected_, focus_;
    quint64 taskRequest_ = 0, eventRequest_ = 0, playRequest_ = 0;
    int page_ = 0, eventPage_ = 0;
    bool allowed_ = false;
    void refresh();
    void refreshEvents();
    void selectTask();
    void act(const QString &action);
    void importFiles();
    void playEvent();
};
