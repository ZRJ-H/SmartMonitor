#include <QtTest>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QSqlDriver>
// Hold connection properties without loading a MySQL client or opening a server.
class BackupConfigDriver : public QSqlDriver {
public:
 bool hasFeature(DriverFeature) const override { return false; }
 void close() override {}
 QSqlResult *createResult() const override { return nullptr; }
 bool open(const QString &, const QString &, const QString &, const QString &, int, const QString &) override { return false; }
};
#include "../service/backupservice.h"
class BackupTests:public QObject {
 Q_OBJECT
private slots:
 void configuredConnectionIsPassedToDump() {
    QTemporaryDir directory;
    QSqlDatabase::registerSqlDriver("QMYSQL",new QSqlDriverCreator<BackupConfigDriver>);
    const QString name="backup-config";
    {
        auto db=QSqlDatabase::addDatabase("QMYSQL",name);
        db.setHostName("configured-host"); db.setPort(23306);
        db.setUserName("configured-user"); db.setPassword("backup-test-password");
        db.setDatabaseName("smart_monitor_verify_backup");
        BackupService service; QSignalSpy result(&service,&BackupService::finished);
        // This test executable handles dump arguments without contacting MySQL.
        QVERIFY(service.start(db,directory.path(),QCoreApplication::applicationFilePath()));
        QTRY_COMPARE_WITH_TIMEOUT(result.size(),1,10000);
        QVERIFY2(result.first().first().toBool(),qPrintable(result.first().at(1).toString()));
        QFile output(result.first().at(1).toString()); QVERIFY(output.open(QIODevice::ReadOnly));
        const auto arguments=output.readAll();
        QVERIFY(arguments.contains("--host=configured-host"));
        QVERIFY(arguments.contains("--port=23306"));
        QVERIFY(arguments.contains("--user=configured-user"));
        QVERIFY(arguments.contains("smart_monitor_verify_backup"));
        QVERIFY(!arguments.contains("backup-test-password"));
    }
    QSqlDatabase::removeDatabase(name);
 }
 void missingToolDoesNotCreateSuccessfulBackup() {
    QTemporaryDir directory;
    auto db=QSqlDatabase::addDatabase("QSQLITE","backup"); db.setDatabaseName(":memory:"); QVERIFY(db.open());
    BackupService service; QSignalSpy result(&service,&BackupService::finished);
    QVERIFY(!service.start(db,directory.path(),"C:/missing/mysqldump.exe"));
    QCOMPARE(result.size(),1); QVERIFY(!result.first().first().toBool());
    QCOMPARE(QDir(directory.path()).entryList({"*.sql"},QDir::Files).size(),0);
 }
};
int main(int argc, char **argv) {
    QCoreApplication app(argc,argv);
    const auto arguments=app.arguments();
    for(const auto &argument:arguments) {
        if(argument.startsWith("--result-file=")) {
            if(qEnvironmentVariable("MYSQL_PWD")!="backup-test-password") return 2;
            QFile output(argument.mid(QString("--result-file=").size()));
            if(!output.open(QIODevice::WriteOnly)) return 3;
            output.write(arguments.join('\n').toUtf8());
            return 0;
        }
    }
    BackupTests test;
    return QTest::qExec(&test,argc,argv);
}
#include "tst_backup.moc"
