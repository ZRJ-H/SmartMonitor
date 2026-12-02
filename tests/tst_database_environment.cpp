#include <QtTest>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QSettings>
#include "../util/dbconn.h"
#include "../util/dbconn_lazy.h"
#include "../util/databaseconfig.h"
#include "../model/configmodel.h"
class DatabaseEnvironmentTests : public QObject {
    Q_OBJECT
    QTemporaryDir directory;
private slots:
    void init() {
        for (const auto key : {"DRIVER", "HOST", "PORT", "USER", "PASSWORD", "NAME"})
            qunsetenv((QByteArray("SMART_MONITOR_DB_") + key).constData());
        qputenv("SMART_MONITOR_DB_CONFIG", directory.filePath("database.ini").toUtf8());
        QFile config(directory.filePath("database.ini")); QVERIFY(config.open(QIODevice::WriteOnly | QIODevice::Truncate));
    }
    void cleanup() { DbConnLazy::releaseDbConn(); DbConn::releaseDbConn(); }
    void missingConfigurationFailsClosed() {
        auto connection = DbConn::getInstance();
        QVERIFY(!connection->isOpen());
        QVERIFY(connection->lastErrorText().contains("SMART_MONITOR_DB_NAME"));
        QVERIFY(connection->database().password().isEmpty());
        QVERIFY(connection->database().userName().isEmpty());
    }
    void iniAndEnvironmentOverrides() {
        QSettings settings(directory.filePath("database.ini"), QSettings::IniFormat);
        settings.setValue("database/driver", "QSQLITE");
        settings.setValue("database/name", directory.filePath("unused.sqlite"));
        settings.setValue("database/host", "configured-host");
        settings.setValue("database/port", 13306);
        settings.setValue("database/user", "configured-user");
        settings.setValue("database/password", "test-only-password");
        settings.sync();
        qputenv("SMART_MONITOR_DB_NAME", ":memory:");
        qputenv("SMART_MONITOR_DB_PORT", "23306");
        qputenv("SMART_MONITOR_DB_PASSWORD", "environment-test-password");
        auto connection = DbConn::getInstance();
        QVERIFY(connection->isOpen());
        auto db = connection->database();
        QCOMPARE(db.databaseName(), QString(":memory:"));
        QCOMPARE(db.hostName(), QString("configured-host"));
        QCOMPARE(db.port(), 23306);
        QCOMPARE(db.userName(), QString("configured-user"));
        QCOMPARE(db.password(), QString("environment-test-password"));
        QVERIFY(!QFile::exists(directory.filePath("unused.sqlite")));
    }
    void missingExplicitFileFailsClosed() {
        qputenv("SMART_MONITOR_DB_CONFIG", directory.filePath("missing.ini").toUtf8());
        qputenv("SMART_MONITOR_DB_DRIVER", "QSQLITE");
        qputenv("SMART_MONITOR_DB_NAME", ":memory:");
        auto connection = DbConn::getInstance();
        QVERIFY(!connection->isOpen());
        QVERIFY(connection->lastErrorText().contains("SMART_MONITOR_DB_CONFIG"));
    }
    void missingMySqlAccountFailsBeforeConnecting() {
        qputenv("SMART_MONITOR_DB_NAME", "smart_monitor_verify_config");
        auto connection = DbConn::getInstance();
        QVERIFY(!connection->isOpen());
        QVERIFY(connection->lastErrorText().contains("SMART_MONITOR_DB_USER"));
    }
    void lazyConnectionUsesSameConfiguration() {
        qputenv("SMART_MONITOR_DB_DRIVER", "QSQLITE");
        qputenv("SMART_MONITOR_DB_NAME", ":memory:");
        auto connection = DbConnLazy::getInstance();
        QVERIFY2(connection->isOpen(), qPrintable(connection->lastErrorText()));
        QVERIFY(connection->getQuery().exec("SELECT 1"));
        QVERIFY(connection->getQuery().next());
        QCOMPARE(connection->getQuery().value(0).toInt(), 1);
    }
    void invalidPort_data() {
        QTest::addColumn<QByteArray>("port");
        for (const auto value : {"0", "65536", "abc", "-1"})
            QTest::newRow(value) << QByteArray(value);
    }
    void invalidPort() {
        QFETCH(QByteArray, port);
        qputenv("SMART_MONITOR_DB_DRIVER", "QSQLITE");
        qputenv("SMART_MONITOR_DB_NAME", ":memory:");
        qputenv("SMART_MONITOR_DB_PORT", port);
        auto connection = DbConn::getInstance();
        QVERIFY(!connection->isOpen());
        QVERIFY(connection->lastErrorText().contains("SMART_MONITOR_DB_PORT"));
    }
    void configuredDatabaseNeverFallsBackToProduction() {
        qputenv("SMART_MONITOR_DB_DRIVER","QSQLITE");
        qputenv("SMART_MONITOR_DB_NAME",":memory:");
        auto connection = DbConn::getInstance();
        QCOMPARE(connection->database().driverName(), QString("QSQLITE"));
        QVERIFY(connection->isOpen());
        QSqlQuery query(connection->database());
        QVERIFY(query.exec("CREATE TABLE sys_config(config_key TEXT PRIMARY KEY,config_value TEXT)"));
        ConfigModel model;
        QVERIFY(model.upsertValue("key","first"));
        QVERIFY(model.upsertValue("key","second"));
        QString value; bool found=false;
        QVERIFY(model.findValue("key",value,found));
        QVERIFY(found); QCOMPARE(value,QString("second"));
    }
    void ensureConnectedReopensClosedDatabase() {
        qputenv("SMART_MONITOR_DB_DRIVER","QSQLITE");
        qputenv("SMART_MONITOR_DB_NAME",directory.filePath("reconnect.sqlite").toUtf8());
        auto connection = DbConn::getInstance();
        QVERIFY(connection->isOpen());
        auto db = connection->database();
        db.close();
        QVERIFY(!db.isOpen());
        QVERIFY(DatabaseConfig::ensureConnected(db));
        QVERIFY(db.isOpen());
    }
};
QTEST_GUILESS_MAIN(DatabaseEnvironmentTests)
#include "tst_database_environment.moc"