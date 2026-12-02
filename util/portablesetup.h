#pragma once
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>
#include <QMap>
#include <cstdlib>

// Only the release entry point opts in; developer/test databases remain unchanged.
namespace PortableSetup {
// Called once on the GUI thread, before any workers exist.
inline bool setPathEnvironment(const char *name, const QString &value) {
#ifdef Q_OS_WIN
    return _wputenv_s(QString::fromLatin1(name).toStdWString().c_str(), value.toStdWString().c_str()) == 0;
#else
    return qputenv(name, value.toUtf8());
#endif
}
inline QString initialize(const QString &bundle, const QString &dataRoot) {
    const QString model = QDir(bundle).filePath("models/yolov8n.onnx");
    if (!QFileInfo::exists(model)) return QStringLiteral("发布包缺少 models/yolov8n.onnx，请完整解压发布包。");
    for (const auto &part : {QString(), QString("records"), QString("images"), QString("backups")})
        if (!QDir().mkpath(QDir(dataRoot).filePath(part))) return QStringLiteral("无法创建数据目录：") + dataRoot;
    const QString connection = "portable-init-" + QUuid::createUuid().toString(QUuid::Id128);
    QString error;
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
        db.setDatabaseName(QDir(dataRoot).filePath("smart-monitor.sqlite"));
        db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=10000");
        auto run = [&]() -> QString {
            if (!db.open()) return db.lastError().text();
            QSqlQuery q(db);
            if (!q.exec("PRAGMA journal_mode=WAL")) return q.lastError().text();
            q.finish();
            if (!q.exec("PRAGMA user_version") || !q.next()) return q.lastError().text();
            const int version = q.value(0).toInt(); q.finish();
            if (version > 1) return QStringLiteral("数据库来自较新版本，请使用较新版程序。");
            if (!db.transaction()) return db.lastError().text();
            const QStringList schema = {
                "CREATE TABLE IF NOT EXISTS admin_user(id INTEGER PRIMARY KEY AUTOINCREMENT,username TEXT NOT NULL UNIQUE COLLATE NOCASE,password TEXT NOT NULL,status INTEGER NOT NULL DEFAULT 1,create_time TEXT DEFAULT CURRENT_TIMESTAMP,last_login_time TEXT)",
                "CREATE TABLE IF NOT EXISTS camera_channel(id INTEGER PRIMARY KEY,channel_num TEXT UNIQUE,camera_name TEXT,is_online INTEGER DEFAULT 0,create_time TEXT DEFAULT CURRENT_TIMESTAMP,update_time TEXT DEFAULT CURRENT_TIMESTAMP)",
                "CREATE TABLE IF NOT EXISTS sys_config(config_key TEXT PRIMARY KEY,config_value TEXT)",
                "CREATE TABLE IF NOT EXISTS video(id INTEGER PRIMARY KEY AUTOINCREMENT,video_name TEXT,video_path TEXT UNIQUE,channel_id INTEGER,start_time TEXT,end_time TEXT,file_size INTEGER,video_type TEXT DEFAULT 'normal',exception_id INTEGER,create_time TEXT DEFAULT CURRENT_TIMESTAMP)",
                "CREATE TABLE IF NOT EXISTS monitor_event(id INTEGER PRIMARY KEY AUTOINCREMENT,event_key TEXT UNIQUE,channel_id INTEGER,event_time TEXT,video_path TEXT,confidence REAL)",
                "CREATE TABLE IF NOT EXISTS exception_log(id INTEGER PRIMARY KEY AUTOINCREMENT,channel_id INTEGER,event_type TEXT DEFAULT 'person',event_time TEXT,event_end_time TEXT,confidence REAL,event_status TEXT DEFAULT 'new',event_desc TEXT,related_video_path TEXT,create_time TEXT DEFAULT CURRENT_TIMESTAMP)",
                "CREATE TABLE IF NOT EXISTS event_media_link(event_key TEXT PRIMARY KEY,exception_id INTEGER,video_id INTEGER)",
                "CREATE TABLE IF NOT EXISTS feature_image(id INTEGER PRIMARY KEY AUTOINCREMENT,image_name TEXT,image_path TEXT UNIQUE,channel_id INTEGER,capture_time TEXT,capture_source TEXT,exception_id INTEGER,video_id INTEGER,video_offset_ms INTEGER,create_time TEXT DEFAULT CURRENT_TIMESTAMP)",
                "CREATE TABLE IF NOT EXISTS operation_log(id INTEGER PRIMARY KEY AUTOINCREMENT,admin_id INTEGER,operation_time TEXT,operation_func TEXT,operation_desc TEXT)",
                "CREATE INDEX IF NOT EXISTS idx_video_channel_start ON video(channel_id,start_time)",
                "CREATE INDEX IF NOT EXISTS idx_event_channel_time ON exception_log(channel_id,event_time)",
                "CREATE INDEX IF NOT EXISTS idx_image_channel_time ON feature_image(channel_id,capture_time)",
                "CREATE INDEX IF NOT EXISTS idx_operation_time ON operation_log(operation_time)"
            };
            for (const auto &sql : schema) if (!q.exec(sql)) { db.rollback(); return q.lastError().text(); }
            for (int ch = 1; ch <= 4; ++ch) {
                q.prepare("INSERT OR IGNORE INTO camera_channel(id,channel_num,camera_name,is_online) VALUES(?,?,?,0)");
                q.addBindValue(ch);
                q.addBindValue(QStringLiteral("CH0%1").arg(ch));
                q.addBindValue(QStringLiteral("通道 %1").arg(ch));
                if (!q.exec()) { db.rollback(); return q.lastError().text(); }
            }
            const QMap<QString, QString> defaults = {
                {"record.directory", QDir(dataRoot).filePath("records")},
                {"video_dir", QDir(dataRoot).filePath("records")},
                {"image_dir", QDir(dataRoot).filePath("images")},
                {"record.segment_seconds", "60"}, {"capture_interval_ms", "40"},
                {"detection.enabled", "1"}, {"detection.model_path", model},
                {"detection.confidence", "0.50"}
            };
            for (auto it=defaults.cbegin();it!=defaults.cend();++it) {
                q.prepare("INSERT OR IGNORE INTO sys_config(config_key,config_value) VALUES(?,?)");
                q.addBindValue(it.key()); q.addBindValue(it.value());
                if (!q.exec()) { db.rollback(); return q.lastError().text(); }
            }
            // Repair only the bundled default after moving the release, preserving custom models.
            q.prepare("UPDATE sys_config SET config_value=? WHERE config_key='detection.model_path' AND config_value=(SELECT config_value FROM sys_config WHERE config_key='portable.bundled_model')");
            q.addBindValue(model);
            if (!q.exec()) { db.rollback(); return q.lastError().text(); }
            q.prepare("INSERT OR REPLACE INTO sys_config VALUES('portable.bundled_model',?)"); q.addBindValue(model);
            if (!q.exec() || !q.exec("PRAGMA user_version=1")) { db.rollback(); return q.lastError().text(); }
            if (!db.commit()) return db.lastError().text();
            return {};
        };
        error = run(); db.close();
    }
    QSqlDatabase::removeDatabase(connection);
    return error;
}
}
