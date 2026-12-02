#include <QtTest>
#include <QTemporaryDir>
#include <QFile>
#include "../util/portablesetup.h"
#include "../service/backupservice.h"
class PortableSetupTests : public QObject {
 Q_OBJECT
private slots:
 void unicodeEnvironmentRoundTrips() {
    const auto path=QString::fromUtf8("C:/中文 用户/本地数据.sqlite");
    QVERIFY(PortableSetup::setPathEnvironment("SMART_MONITOR_PATH_TEST",path));
    QCOMPARE(qEnvironmentVariable("SMART_MONITOR_PATH_TEST"),path);
    qunsetenv("SMART_MONITOR_PATH_TEST");
 }
 void freshInstallPreservesDataAndRelocatesModel() {
    QTemporaryDir dir; const auto bundle=dir.path()+"/发布 包"; const auto data=dir.path()+"/用户 数据";
    QVERIFY(QDir().mkpath(bundle+"/models")); QFile model(bundle+"/models/yolov8n.onnx"); QVERIFY(model.open(QIODevice::WriteOnly)); model.write("test"); model.close();
    QCOMPARE(PortableSetup::initialize(bundle,data),QString());
    auto db=QSqlDatabase::addDatabase("QSQLITE","portable-test"); db.setDatabaseName(data+"/smart-monitor.sqlite"); QVERIFY(db.open());
    QSqlQuery q(db);
    QVERIFY(q.exec("SELECT count(*) FROM camera_channel WHERE id BETWEEN 1 AND 4")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),4); q.finish();
    QVERIFY(q.exec("INSERT INTO admin_user(username,password) VALUES('tester01','hash')"));
    QVERIFY(q.exec("UPDATE sys_config SET config_value='0' WHERE config_key='detection.enabled'"));
    QVERIFY(q.exec("INSERT INTO video(video_name,video_path,channel_id) VALUES('record','record.mp4',1)"));
    QCOMPARE(PortableSetup::initialize(bundle,data),QString());
    QVERIFY(q.exec("SELECT count(*) FROM admin_user")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),1); q.finish();
    QVERIFY(q.exec("SELECT config_value FROM sys_config WHERE config_key='detection.enabled'")); QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),QString("0")); q.finish();
    const auto moved=dir.path()+"/搬移 Release"; QVERIFY(QDir().rename(bundle,moved));
    QCOMPARE(PortableSetup::initialize(moved,data),QString());
    QVERIFY(q.exec("SELECT config_value FROM sys_config WHERE config_key='detection.model_path'")); QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),moved+"/models/yolov8n.onnx"); q.finish();
    BackupService backup; QSignalSpy done(&backup,&BackupService::finished);
    QVERIFY(backup.start(db,data+"/backups","missing-mysqldump")); QCOMPARE(done.size(),1); QVERIFY(done[0][0].toBool());
    auto copy=QSqlDatabase::addDatabase("QSQLITE","backup-copy"); copy.setDatabaseName(done[0][1].toString()); QVERIFY(copy.open());
    QSqlQuery read(copy); QVERIFY(read.exec("SELECT count(*) FROM video")); QVERIFY(read.next()); QCOMPARE(read.value(0).toInt(),1);
 }
 void missingModelFailsClearly() { QTemporaryDir dir; QVERIFY(!PortableSetup::initialize(dir.path(),dir.path()+"/data").isEmpty()); }
};
QTEST_GUILESS_MAIN(PortableSetupTests)
#include "tst_portable_setup.moc"
