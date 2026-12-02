#include "analysispage.h"
#include "../../service/analysis/analysisservice.h"
#include <QAudioOutput>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMediaPlayer>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QTableView>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVideoWidget>

namespace {
QString txt(const QJsonObject &o, const char *key) { return o.value(key).toString(); }
qint64 num(const QJsonObject &o, const char *key) { return o.value(key).toVariant().toLongLong(); }
QString timeText(qint64 ms) {
    return QString("%1:%2.%3")
        .arg(ms / 60000)
        .arg((ms / 1000) % 60, 2, 10, QChar('0'))
        .arg(ms % 1000, 3, 10, QChar('0'));
}
QString stateName(const QString &s) {
    static const QMap<QString, QString> names{
        {"Queued", "排队中"},      {"Validating", "校验中"}, {"Running", "分析中"}, {"Paused", "已暂停"},
        {"Interrupted", "待恢复"}, {"Completed", "已完成"},  {"Failed", "失败"},    {"Cancelled", "已取消"}};
    return names.value(s, s);
}
QPushButton *button(QHBoxLayout *layout, const QString &label, const QString &name = {}) {
    auto b = new QPushButton(label);
    b->setObjectName(name);
    layout->addWidget(b);
    return b;
}
QTableView *table(QWidget *parent, QStandardItemModel *&model, const QStringList &headers,
                  const QString &name) {
    auto view = new QTableView(parent);
    view->setObjectName(name);
    model = new QStandardItemModel(view);
    model->setHorizontalHeaderLabels(headers);
    view->setModel(model);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->setSelectionMode(QAbstractItemView::SingleSelection);
    view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    view->verticalHeader()->hide();
    view->setAlternatingRowColors(true);
    return view;
}
void append(QStandardItemModel *model, const QStringList &values) {
    QList<QStandardItem *> cells;
    for (const auto &v : values) {
        auto item = new QStandardItem(v);
        item->setToolTip(v);
        cells << item;
    }
    model->appendRow(cells);
}
} // namespace
AnalysisLogView::AnalysisLogView(AnalysisService *service, QWidget *parent)
    : QWidget(parent), service_(service) {
    auto root = new QVBoxLayout(this);
    auto filters = new QHBoxLayout;
    task_ = new QLineEdit;
    task_->setPlaceholderText("任务编号（可选）");
    batch_ = new QLineEdit;
    batch_->setPlaceholderText("批次编号（可选）");
    filter_ = new QLineEdit;
    filter_->setPlaceholderText("错误码 / 日志关键字");
    for (auto w : {task_, batch_, filter_})
        filters->addWidget(w);
    auto search = button(filters, "查询");
    root->addLayout(filters);
    table_ = table(this, model_, {"时间", "任务 / 尝试", "操作者", "代码", "说明"}, "analysisLogs");
    root->addWidget(table_);
    auto actions = new QHBoxLayout;
    auto previous = button(actions, "上一页"), next = button(actions, "下一页"),
         exportButton = button(actions, "导出当前页"), jump = button(actions, "转到任务");
    status_ = new QLabel;
    actions->addWidget(status_, 1);
    root->addLayout(actions);
    connect(search, &QPushButton::clicked, this, [this] {
        page_ = 0;
        refresh();
    });
    connect(previous, &QPushButton::clicked, this, [this] {
        page_ = qMax(0, page_ - 1);
        refresh();
    });
    connect(next, &QPushButton::clicked, this, [this] {
        if (rows_.size() == 100) {
            ++page_;
            refresh();
        }
    });
    connect(jump, &QPushButton::clicked, this, [this] {
        const int i = table_->currentIndex().row();
        if (i >= 0 && i < rows_.size())
            emit taskRequested(txt(rows_[i].toObject(), "task"));
    });
    connect(exportButton, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getSaveFileName(this, "导出当前页日志", {}, "JSON (*.json)");
        if (path.isEmpty())
            return;
        QJsonArray safe;
        for (const auto &row : rows_) {
            auto o = row.toObject();
            o.remove("actor");
            o.remove("message");
            safe.append(o);
        }
        QSaveFile file(path);
        const auto bytes = QJsonDocument(safe).toJson();
        const bool ok = file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
        status_->setText(ok ? "已导出；省略操作者与可能含路径的说明" : "导出失败");
    });
    connect(service_, &AnalysisService::resultReady, this, [this](quint64 id, const QJsonObject &response) {
        if (id != request_ || !isEnabled())
            return;
        request_ = 0;
        if (response.contains("error")) {
            status_->setText(txt(response, "error"));
            return;
        }
        rows_ = response["rows"].toArray();
        model_->removeRows(0, model_->rowCount());
        for (const auto &v : rows_) {
            const auto r = v.toObject();
            append(model_, {txt(r, "time"), txt(r, "task") + " / " + QString::number(num(r, "attempt")),
                            QString::number(num(r, "actor")), txt(r, "code"), txt(r, "message")});
        }
        status_->setText(QString("第 %1 页 · 共 %2 条").arg(page_ + 1).arg(num(response, "total")));
    });
    auto timer = new QTimer(this);
    timer->setInterval(1500);
    connect(timer, &QTimer::timeout, this, [this] {
        if (isVisible() && isEnabled() && !request_)
            refresh();
    });
    timer->start();
}
void AnalysisLogView::setTask(const QString &id) {
    task_->setText(id);
    page_ = 0;
    request_ = 0;
    refresh();
}
void AnalysisLogView::clearSession() {
    request_ = 0;
    rows_ = {};
    model_->removeRows(0, model_->rowCount());
    task_->clear();
    batch_->clear();
    filter_->clear();
    status_->clear();
}
void AnalysisLogView::refresh() {
    if (!isEnabled() || request_)
        return;
    request_ = service_->query({{"kind", "logs"},
                                {"task", task_->text()},
                                {"batch", batch_->text()},
                                {"filter", filter_->text()},
                                {"page", page_}});
}

AnalysisPlaybackView::AnalysisPlaybackView(QWidget *parent) : QWidget(parent) {
    auto root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    auto video = new QVideoWidget;
    video->setMinimumHeight(150);
    root->addWidget(video, 1);
    player_ = new QMediaPlayer(this);
    player_->setObjectName("analysisPlayer");
    auto audio = new QAudioOutput(this);
    player_->setAudioOutput(audio);
    player_->setVideoOutput(video);
    slider_ = new QSlider(Qt::Horizontal);
    root->addWidget(slider_);
    auto actions = new QHBoxLayout;
    play_ = button(actions, "播放", "analysisPlayStop");
    pause_ = button(actions, "暂停", "analysisPauseResume");
    auto speed = new QComboBox;
    for (double rate : {.5, 1., 1.5, 2.})
        speed->addItem(QString::number(rate) + "×", rate);
    speed->setCurrentIndex(1);
    actions->addWidget(speed);
    root->addLayout(actions);
    status_ = new QLabel("选择检测事件，定位原视频");
    status_->setWordWrap(true);
    root->addWidget(status_);
    connect(play_, &QPushButton::clicked, this, [this] {
        if (play_->text() == "停止") {
            reset();
            emit stopped();
        } else if (!player_->source().isEmpty())
            player_->play();
    });
    connect(pause_, &QPushButton::clicked, this, [this] {
        if (player_->playbackState() == QMediaPlayer::PlayingState)
            player_->pause();
        else
            player_->play();
    });
    connect(speed, &QComboBox::currentIndexChanged, this,
            [this, speed] { player_->setPlaybackRate(speed->currentData().toDouble()); });
    connect(player_, &QMediaPlayer::playbackStateChanged, this, [this] { controls(); });
    connect(player_, &QMediaPlayer::durationChanged, this,
            [this](qint64 d) { slider_->setRange(0, int(qMin<qint64>(d, 2147483647))); });
    connect(player_, &QMediaPlayer::positionChanged, this, [this](qint64 p) {
        if (!slider_->isSliderDown())
            slider_->setValue(int(p));
    });
    connect(slider_, &QSlider::sliderReleased, this, [this] { player_->setPosition(slider_->value()); });
    connect(player_, &QMediaPlayer::mediaStatusChanged, this, [this](QMediaPlayer::MediaStatus s) {
        if ((s == QMediaPlayer::LoadedMedia || s == QMediaPlayer::BufferedMedia) && offset_ >= 0) {
            player_->setPosition(offset_);
            offset_ = -1;
            player_->play();
        }
    });
    connect(player_, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error, const QString &e) {
        status_->setText("回放失败：" + e);
        controls();
    });
    controls();
}
void AnalysisPlaybackView::controls() {
    const auto state = player_->playbackState();
    play_->setEnabled(!player_->source().isEmpty());
    play_->setText(state == QMediaPlayer::StoppedState ? "播放" : "停止");
    pause_->setText(state == QMediaPlayer::PausedState ? "继续" : "暂停");
    pause_->setEnabled(state != QMediaPlayer::StoppedState);
}
void AnalysisPlaybackView::validating() {
    reset();
    status_->setText("正在校验原视频内容…");
    play_->setText("停止");
    play_->setEnabled(true);
}
void AnalysisPlaybackView::play(const QString &path, qint64 offset) {
    reset();
    offset_ = offset;
    status_->setText(QFileInfo(path).fileName() + " · " + timeText(offset));
    player_->setSource(QUrl::fromLocalFile(path));
    controls();
}
void AnalysisPlaybackView::reset() {
    offset_ = -1;
    player_->stop();
    player_->setSource({});
    slider_->setValue(0);
    status_->setText("选择检测事件，定位原视频");
    controls();
}

AnalysisPage::AnalysisPage(AnalysisService *service, QWidget *parent) : QWidget(parent), service_(service) {
    setObjectName("videoAnalysisPage");
    auto root = new QVBoxLayout(this);
    root->setContentsMargins(18, 12, 18, 12);
    auto title = new QLabel("本地视频智能分析");
    title->setStyleSheet("font-size:22px;font-weight:600;");
    root->addWidget(title);
    auto profile = new QHBoxLayout;
    modelPath_ = new QLineEdit;
    modelPath_->setObjectName("analysisModelPath");
    modelPath_->setPlaceholderText("选择 YOLO ONNX 模型");
    modelPath_->setToolTip("参数仅用于新导入任务；已有任务保留创建时参数");
    profile->addWidget(modelPath_, 1);
    auto browse = button(profile, "选择模型");
    threshold_ = new QDoubleSpinBox;
    threshold_->setRange(.01, 1);
    threshold_->setSingleStep(.05);
    threshold_->setValue(.5);
    profile->addWidget(new QLabel("置信度"));
    profile->addWidget(threshold_);
    interval_ = new QSpinBox;
    interval_->setRange(100, 3000);
    interval_->setSingleStep(100);
    interval_->setValue(500);
    interval_->setSuffix(" ms");
    profile->addWidget(new QLabel("采样间隔"));
    profile->addWidget(interval_);
    gpu_ = new QCheckBox("优先 GPU");
    profile->addWidget(gpu_);
    root->addLayout(profile);
    connect(browse, &QPushButton::clicked, this, [this] {
        const auto p = QFileDialog::getOpenFileName(this, "选择模型", {}, "ONNX (*.onnx)");
        if (!p.isEmpty())
            modelPath_->setText(p);
    });
    connect(gpu_, &QCheckBox::toggled, this, &AnalysisPage::gpuToggleRequested);
    auto toolbar = new QHBoxLayout;
    auto add = button(toolbar, "添加视频", "analysisImport"),
         start = button(toolbar, "开始队列", "analysisStart"),
         stop = button(toolbar, "暂停派发", "analysisStopQueue");
    connect(add, &QPushButton::clicked, this, &AnalysisPage::importFiles);
    connect(start, &QPushButton::clicked, this, [this] { service_->command({{"action", "start"}}); });
    connect(stop, &QPushButton::clicked, this, [this] { service_->command({{"action", "stopQueue"}}); });
    for (const auto &pair : QList<QPair<QString, QString>>{
             {"暂停所选", "pause"}, {"继续", "resume"}, {"取消", "cancel"}, {"重试", "retry"}}) {
        auto b = button(toolbar, pair.first, "analysis_" + pair.second);
        connect(b, &QPushButton::clicked, this, [this, pair] { act(pair.second); });
    }
    wholeBatch_ = new QCheckBox("作用于整个批次");
    toolbar->addWidget(wholeBatch_);
    toolbar->addStretch();
    root->addLayout(toolbar);
    auto filters = new QHBoxLayout;
    filter_ = new QLineEdit;
    filter_->setPlaceholderText("文件名 / 批次名称");
    states_ = new QComboBox;
    states_->addItem("全部状态", "");
    for (const auto &s :
         {"Queued", "Validating", "Running", "Paused", "Interrupted", "Completed", "Failed", "Cancelled"})
        states_->addItem(stateName(s), s);
    batches_ = new QComboBox;
    batches_->setMinimumWidth(180);
    batches_->addItem("全部批次", "");
    filters->addWidget(filter_, 1);
    filters->addWidget(states_);
    filters->addWidget(batches_);
    auto search = button(filters, "筛选");
    root->addLayout(filters);
    connect(search, &QPushButton::clicked, this, [this] {
        page_ = 0;
        taskRequest_ = 0;
        refresh();
    });
    auto splitter = new QSplitter(Qt::Horizontal);
    tasks_ = table(this, taskModel_, {"视频", "批次", "状态", "进度", "事件"}, "analysisTasks");
    splitter->addWidget(tasks_);
    auto right = new QWidget;
    auto detailLayout = new QVBoxLayout(right);
    detailLayout->setContentsMargins(0, 0, 0, 0);
    player_ = new AnalysisPlaybackView;
    detailLayout->addWidget(player_, 2);
    auto tabs = new QTabWidget;
    auto eventPanel = new QWidget;
    auto eventLayout = new QVBoxLayout(eventPanel);
    events_ = table(this, eventModel_, {"开始", "结束", "置信度", "状态"}, "analysisEvents");
    eventLayout->addWidget(events_);
    auto eventActions = new QHBoxLayout;
    auto sourcePlay = button(eventActions, "原视频", "analysisSourcePlay");
    auto play = button(eventActions, "定位播放"), picture = button(eventActions, "查看截图"),
         previousEvent = button(eventActions, "上一页"), nextEvent = button(eventActions, "下一页"),
         relocate = button(eventActions, "重定位原视频");
    eventLayout->addLayout(eventActions);
    tabs->addTab(eventPanel, "检测事件");
    logs_ = new AnalysisLogView(service_);
    tabs->addTab(logs_, "任务日志");
    details_ = new QLabel;
    details_->setWordWrap(true);
    details_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    tabs->addTab(details_, "参数详情");
    detailLayout->addWidget(tabs, 2);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 5);
    splitter->setStretchFactor(1, 6);
    root->addWidget(splitter, 1);
    auto footer = new QHBoxLayout;
    auto previous = button(footer, "上一页"), next = button(footer, "下一页");
    status_ = new QLabel;
    status_->setWordWrap(true);
    footer->addWidget(status_, 1);
    root->addLayout(footer);
    resources_ = new QLabel("本程序资源：等待采样 · 离线并发 1");
    root->addWidget(resources_);
    connect(previous, &QPushButton::clicked, this, [this] {
        page_ = qMax(0, page_ - 1);
        taskRequest_ = 0;
        refresh();
    });
    connect(next, &QPushButton::clicked, this, [this] {
        if (taskRows_.size() == 50) {
            ++page_;
            taskRequest_ = 0;
            refresh();
        }
    });
    connect(tasks_->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this] { selectTask(); });
    connect(sourcePlay, &QPushButton::clicked, this, [this] {
        if (!allowed_ || selected_.isEmpty())
            return;
        player_->validating();
        playRequest_ = service_->query({{"kind", "play"}, {"task", selected_}});
    });
    connect(play, &QPushButton::clicked, this, &AnalysisPage::playEvent);
    connect(events_, &QTableView::doubleClicked, this, [this] { playEvent(); });
    connect(player_, &AnalysisPlaybackView::stopped, this, [this] { playRequest_ = 0; });
    connect(previousEvent, &QPushButton::clicked, this, [this] {
        eventPage_ = qMax(0, eventPage_ - 1);
        eventRequest_ = 0;
        refreshEvents();
    });
    connect(nextEvent, &QPushButton::clicked, this, [this] {
        if (eventRows_.size() == 50) {
            ++eventPage_;
            eventRequest_ = 0;
            refreshEvents();
        }
    });
    connect(picture, &QPushButton::clicked, this, [this] {
        const int i = events_->currentIndex().row();
        if (i < 0 || i >= eventRows_.size())
            return;
        QPixmap image(txt(eventRows_[i].toObject(), "image"));
        if (image.isNull()) {
            status_->setText("截图缺失或损坏");
            return;
        }
        auto dialog = new QDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowTitle("事件截图");
        auto layout = new QVBoxLayout(dialog);
        auto scroll = new QScrollArea;
        auto label = new QLabel;
        label->setPixmap(image);
        scroll->setWidget(label);
        layout->addWidget(scroll);
        dialog->resize(800, 600);
        dialog->show();
    });
    connect(relocate, &QPushButton::clicked, this, [this] {
        if (selected_.isEmpty())
            return;
        const auto path = QFileDialog::getOpenFileName(this, "选择同一内容的原视频");
        if (!path.isEmpty())
            service_->command({{"action", "relocate"}, {"task", selected_}, {"path", path}});
    });
    connect(service_, &AnalysisService::changed, this, [this] {
        if (allowed_ && isVisible())
            refresh();
    });
    connect(service_, &AnalysisService::commandFinished, this,
            [this](const QString &, bool ok, const QString &message) {
                if (allowed_) {
                    status_->setText(ok ? "命令完成" : message);
                    refresh();
                }
            });
    connect(service_, &AnalysisService::warning, this,
            [this](const QString &message) { status_->setText(message); });
    connect(service_, &AnalysisService::resultReady, this, [this](quint64 id, const QJsonObject &response) {
        if (!allowed_)
            return;
        if (id == playRequest_) {
            playRequest_ = 0;
            if (response.contains("error")) {
                player_->reset();
                status_->setText(txt(response, "error"));
                return;
            }
            const auto event = response["event"].toObject();
            player_->play(txt(event, "path"), num(event, "start_ms"));
            return;
        }
        if (id == taskRequest_) {
            taskRequest_ = 0;
            if (response.contains("error")) {
                status_->setText(txt(response, "error"));
                return;
            }
            page_ = response["page"].toInt();
            QSignalBlocker block(tasks_->selectionModel());
            taskRows_ = response["rows"].toArray();
            taskModel_->removeRows(0, taskModel_->rowCount());
            int rowIndex = -1;
            for (int i = 0; i < taskRows_.size(); ++i) {
                const auto r = taskRows_[i].toObject();
                const qint64 duration = num(r, "duration"), position = num(r, "next_ms");
                const QString progress =
                    txt(r, "state") == "Completed" ? "100%"
                    : duration > 0 ? QString::number(qMin<qint64>(99, position * 100 / duration)) + "%"
                                   : timeText(position);
                append(taskModel_,
                       {QFileInfo(txt(r, "path")).fileName(), txt(r, "batch_name"),
                        stateName(txt(r, "state")), progress, QString::number(num(r, "event_count"))});
                if (txt(r, "id") == selected_ || txt(r, "id") == focus_)
                    rowIndex = i;
            }
            {
                QSignalBlocker b(batches_);
                const QString selected = batches_->currentData().toString();
                batches_->clear();
                batches_->addItem("全部批次", "");
                for (const auto &v : response["batches"].toArray()) {
                    const auto r = v.toObject();
                    batches_->addItem(QString("%1 · 完成 %2/%3 · 失败 %4")
                                          .arg(txt(r, "name"))
                                          .arg(num(r, "completed"))
                                          .arg(num(r, "total"))
                                          .arg(num(r, "failed")),
                                      txt(r, "id"));
                }
                batches_->setCurrentIndex(qMax(0, batches_->findData(selected)));
            }
            status_->setText(QString("第 %1 页 · 共 %2 个任务 · %3")
                                 .arg(page_ + 1)
                                 .arg(num(response, "total"))
                                 .arg(response["throttled"].toBool() ? "为实时监控让出资源"
                                      : response["queue"].toBool()   ? "队列运行中（并发 1）"
                                                                     : "已暂停派发；当前任务继续"));
            if (rowIndex >= 0)
                tasks_->selectRow(rowIndex);
            block.unblock();
            if (!focus_.isEmpty() && rowIndex >= 0) {
                focus_.clear();
                selectTask();
            }
            return;
        }
        if (id == eventRequest_) {
            eventRequest_ = 0;
            if (response.contains("error")) {
                status_->setText(txt(response, "error"));
                return;
            }
            const auto t = response["task"].toObject();
            if (txt(t, "id") != selected_)
                return;
            eventRows_ = response["rows"].toArray();
            const int selected = events_->currentIndex().row();
            eventModel_->removeRows(0, eventModel_->rowCount());
            for (const auto &v : eventRows_) {
                const auto e = v.toObject();
                append(eventModel_, {timeText(num(e, "start_ms")), timeText(num(e, "end_ms")),
                                     QString::number(e["confidence"].toDouble(), 'f', 2),
                                     e["closed"].toInt() ? "已结束" : "持续中"});
            }
            if (selected >= 0 && selected < eventRows_.size())
                events_->selectRow(selected);
            details_->setText(
                QString("任务：%1\n批次：%2\n源文件：%3\n模型：%4\n置信度：%5 · 采样：%6 ms · 合并间隔：%7 "
                        "ms\n尝试：%8 · 后端：%9\n分析身份：%10\n%11\n事件第 %12 页，共 %13 条")
                    .arg(txt(t, "id"), txt(t, "batch"), txt(t, "path"), txt(t, "model"))
                    .arg(t["threshold"].toDouble())
                    .arg(num(t, "interval_ms"))
                    .arg(num(t, "gap_ms"))
                    .arg(num(t, "attempt"))
                    .arg(txt(t, "backend"), txt(t, "analysis"), txt(t, "error"))
                    .arg(eventPage_ + 1)
                    .arg(num(response, "total")));
        }
    });
    auto timer = new QTimer(this);
    timer->setInterval(800);
    connect(timer, &QTimer::timeout, this, [this] {
        if (allowed_ && isVisible()) {
            refresh();
            refreshEvents();
        }
    });
    timer->start();
    setAccessEnabled(false);
}
void AnalysisPage::setAccessEnabled(bool allowed) {
    allowed_ = allowed;
    setEnabled(allowed);
    if (!allowed) {
        taskRequest_ = eventRequest_ = playRequest_ = 0;
        selected_.clear();
        taskRows_ = {};
        eventRows_ = {};
        taskModel_->removeRows(0, taskModel_->rowCount());
        eventModel_->removeRows(0, eventModel_->rowCount());
        details_->clear();
        logs_->clearSession();
        player_->reset();
        for (auto d : findChildren<QDialog *>())
            d->close();
    } else
        refresh();
}
void AnalysisPage::setDefaultModel(const QString &path, double threshold) {
    if (modelPath_->text().isEmpty()) {
        modelPath_->setText(path);
        threshold_->setValue(threshold);
    }
}
void AnalysisPage::setGpuPreference(bool enabled) {
    QSignalBlocker b(gpu_);
    gpu_->setChecked(enabled);
}
void AnalysisPage::setResourceUsage(double cpu, double gpu, double memory) {
    const auto p = [](double n) { return n < 0 ? QString("—") : QString::number(n, 'f', 1) + "%"; };
    resources_->setText(
        QString("本程序资源：CPU %1 · GPU %2 · 内存 %3 · 离线并发 1").arg(p(cpu), p(gpu), p(memory)));
}
void AnalysisPage::focusTask(const QString &id) {
    focus_ = id;
    selected_ = id;
    filter_->clear();
    states_->setCurrentIndex(0);
    batches_->setCurrentIndex(0);
    page_ = 0;
    taskRequest_ = 0;
    refresh();
    eventRequest_ = 0;
    refreshEvents();
    logs_->setTask(id);
}
void AnalysisPage::refresh() {
    if (!allowed_ || taskRequest_)
        return;
    taskRequest_ = service_->query({{"kind", "tasks"},
                                    {"page", page_},
                                    {"focus", focus_},
                                    {"filter", filter_->text()},
                                    {"state", states_->currentData().toString()},
                                    {"batch", batches_->currentData().toString()}});
}
void AnalysisPage::refreshEvents() {
    if (!allowed_ || selected_.isEmpty() || eventRequest_)
        return;
    eventRequest_ = service_->query({{"kind", "events"}, {"task", selected_}, {"page", eventPage_}});
}
void AnalysisPage::selectTask() {
    const int i = tasks_->currentIndex().row();
    if (i < 0 || i >= taskRows_.size())
        return;
    const QString id = txt(taskRows_[i].toObject(), "id");
    if (selected_ != id) {
        selected_ = id;
        eventPage_ = 0;
        eventRequest_ = playRequest_ = 0;
        player_->reset();
        eventRows_ = {};
        eventModel_->removeRows(0, eventModel_->rowCount());
        logs_->setTask(id);
    }
    refreshEvents();
}
void AnalysisPage::act(const QString &action) {
    const int i = tasks_->currentIndex().row();
    if (i < 0 || i >= taskRows_.size()) {
        status_->setText("请先选择任务");
        return;
    }
    const auto row = taskRows_[i].toObject();
    QJsonObject command{{"action", action}};
    if (wholeBatch_->isChecked())
        command["batch"] = row["batch"];
    else {
        command["task"] = row["id"];
        command["revision"] = row["revision"];
    }
    status_->setText("正在提交控制请求，将在当前采样结束后生效…");
    service_->command(command);
}
void AnalysisPage::importFiles() {
    const auto paths = QFileDialog::getOpenFileNames(
        this, "添加视频", {}, "视频 (*.mp4 *.avi *.mkv *.mov *.m4v *.wmv);;所有文件 (*)");
    if (paths.isEmpty())
        return;
    bool ok = false;
    const auto name =
        QInputDialog::getText(this, "批次名称", "为本次导入命名", QLineEdit::Normal, "视频批次", &ok);
    if (!ok)
        return;
    service_->command({{"action", "import"},
                       {"paths", QJsonArray::fromStringList(paths)},
                       {"name", name},
                       {"model", modelPath_->text()},
                       {"threshold", threshold_->value()},
                       {"interval", interval_->value()},
                       {"gap", 3000}});
}
void AnalysisPage::playEvent() {
    const int i = events_->currentIndex().row();
    if (!allowed_ || i < 0 || i >= eventRows_.size())
        return;
    player_->validating();
    playRequest_ =
        service_->query({{"kind", "play"}, {"task", selected_}, {"event", eventRows_[i].toObject()["id"]}});
}
