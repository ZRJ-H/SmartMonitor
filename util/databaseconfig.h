#pragma once
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QSqlDatabase>
#include <QSqlQuery>

// Load once before opening a connection. An explicitly empty environment value
// overrides the INI value too (in particular an intentionally empty password).
namespace DatabaseConfig {
inline QString configure(QSqlDatabase &db, const QString &connectionName = QSqlDatabase::defaultConnection) {
    const QString path = qEnvironmentVariable("SMART_MONITOR_DB_CONFIG",
        QDir(QCoreApplication::applicationDirPath()).filePath("database.ini"));
    if (qEnvironmentVariableIsSet("SMART_MONITOR_DB_CONFIG") && !QFileInfo(path).isFile())
        return QStringLiteral("数据库配置文件不存在，请检查 SMART_MONITOR_DB_CONFIG。");
    QSettings settings(path, QSettings::IniFormat);
    const auto value = [&](const char *key, const QString &fallback = QString()) {
        const QByteArray env = "SMART_MONITOR_DB_" + QByteArray(key).toUpper();
        return qEnvironmentVariableIsSet(env.constData()) ? qEnvironmentVariable(env.constData())
            : settings.value("database/" + QString::fromLatin1(key), fallback).toString();
    };
    const QString driver = value("driver", "QMYSQL").trimmed();
    const QString name = value("name");
    const QString host = value("host");
    const QString user = value("user");
    bool validPort = false;
    const int port = value("port", "3306").toInt(&validPort);
    if (settings.status() != QSettings::NoError)
        return QStringLiteral("无法读取数据库配置文件，请检查 database.ini。");
    if (name.trimmed().isEmpty())
        return QStringLiteral("请配置 SMART_MONITOR_DB_NAME 或 database.ini 的 database/name。");
    if (driver.isEmpty()) return QStringLiteral("SMART_MONITOR_DB_DRIVER 不能为空。");
    if (!validPort || port < 1 || port > 65535)
        return QStringLiteral("SMART_MONITOR_DB_PORT / database/port 必须为 1 到 65535 的整数。");
    if (driver == "QMYSQL" && (host.trimmed().isEmpty() || user.trimmed().isEmpty()))
        return QStringLiteral("请配置 SMART_MONITOR_DB_HOST、SMART_MONITOR_DB_USER 或对应 database.ini 项。");
    db = QSqlDatabase::addDatabase(driver, connectionName);
    db.setHostName(host);
    db.setPort(port);
    db.setUserName(user);
    db.setPassword(value("password"));
    db.setDatabaseName(name);
    return {};
}

// Reopen closed or MySQL-timed-out connections transparently for long-running workers.
inline bool ensureConnected(QSqlDatabase &db) {
    if (!db.isValid()) return false;
    if (!db.isOpen()) return db.open();
    if (db.driverName() == QStringLiteral("QMYSQL")) {
        QSqlQuery ping(db);
        if (ping.exec(QStringLiteral("SELECT 1"))) return true;
        ping.finish();
        db.close();
        return db.open();
    }
    return true;
}
}