#include <QtTest>
#include <QTemporaryDir>
#include <QSqlQuery>
#include <QFile>
#include <QDir>
#include <QBuffer>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include "../service/mediarecoveryservice.h"
class MediaRecoveryTests:public QObject {
 Q_OBJECT
private slots:
 void replaysEventImages_data(){
    QTest::addColumn<int>("version");
    QTest::newRow("legacy-inline-png") << 1;
    QTest::newRow("external-jpeg") << 2;
 }
 void replaysEventImages(){
    QFETCH(int, version);
    QTemporaryDir dir;
    const QString queue=dir.filePath("pending");
    QVERIFY(QDir().mkpath(queue));
    const auto now=QDateTime::currentDateTime();
    QFile videoFile(dir.filePath("sealed.mp4"));
    QVERIFY(videoFile.open(QIODevice::WriteOnly));
    videoFile.write("video");
    videoFile.close();
    Video video("sealed.mp4",videoFile.fileName(),1,now,now.addSecs(3),5);
    QImage frame(24,16,QImage::Format_RGB32);
    frame.fill(Qt::red);
    QString manifest,error,sidecar;
    if(version==2){
        MediaRecoveryService staging({},queue,dir.filePath("images"));
        QVERIFY2(staging.stage(video,"sample",.9,{frame},{750},false,manifest,error),qPrintable(error));
        QFile file(manifest);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto object=QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(object["version"].toInt(),2);
        QVERIFY(!object.contains("frames"));
        const QString filename=QFileInfo(manifest).completeBaseName()+".frame0.jpg";
        QCOMPARE(object["frameFiles"].toArray(),QJsonArray{filename});
        sidecar=QDir(queue).filePath(filename);
        QCOMPARE(QImageReader::imageFormat(sidecar),QByteArray("jpeg"));
    } else {
        QByteArray bytes;
        QBuffer buffer(&bytes);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(frame.save(&buffer,"PNG"));
        QJsonObject legacy{{"version",1},{"key","sample"},{"name","sealed.mp4"},
            {"path",videoFile.fileName()},{"channel",1},{"size","5"},{"confidence",.9},
            {"start",now.toString(Qt::ISODateWithMs)},{"end",now.addSecs(3).toString(Qt::ISODateWithMs)},
            {"complete",false},{"offsets",QJsonArray{"750"}},
            {"frames",QJsonArray{QString::fromLatin1(bytes.toBase64())}}};
        manifest=QDir(queue).filePath("legacy.json");
        QFile file(manifest);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(QJsonDocument(legacy).toJson())>0);
    }
    auto db=QSqlDatabase::addDatabase("QSQLITE",QString("replay-v%1").arg(version));
    db.setDatabaseName(":memory:");
    QVERIFY(db.open());
    MediaRecoveryService service(db,queue,dir.filePath("images"));
    QStringList errors;
    QCOMPARE(service.replay(errors),0);
    QVERIFY(!errors.isEmpty());
    QVERIFY(QFile::exists(manifest));
    if(version==2) QVERIFY(QFile::exists(sidecar));
    QSqlQuery q(db);
    QVERIFY(q.exec("CREATE TABLE video(id INTEGER PRIMARY KEY,video_name TEXT,video_path TEXT UNIQUE,channel_id INTEGER,start_time TEXT,end_time TEXT,file_size INTEGER,video_type TEXT,exception_id INTEGER)"));
    QVERIFY(q.exec("CREATE TABLE exception_log(id INTEGER PRIMARY KEY,channel_id INTEGER,event_type TEXT,event_time TEXT,event_end_time TEXT,confidence REAL,event_status TEXT,event_desc TEXT,related_video_path TEXT)"));
    QVERIFY(q.exec("CREATE TABLE monitor_event(id INTEGER PRIMARY KEY,event_key TEXT UNIQUE,channel_id INTEGER,event_time TEXT,video_path TEXT,confidence REAL)"));
    QVERIFY(q.exec("CREATE TABLE event_media_link(event_key TEXT PRIMARY KEY,exception_id INTEGER,video_id INTEGER)"));
    QVERIFY(q.exec("CREATE TABLE feature_image(id INTEGER PRIMARY KEY,image_name TEXT,image_path TEXT UNIQUE,channel_id INTEGER,capture_time TEXT,capture_source TEXT,exception_id INTEGER,video_id INTEGER,video_offset_ms INTEGER)"));
    QCOMPARE(service.replay(errors),1);
    QVERIFY(errors.isEmpty());
    QVERIFY(!QFile::exists(manifest));
    if(version==2) QVERIFY(!QFile::exists(sidecar));
    QVERIFY(QFile::exists(videoFile.fileName()));
    QVERIFY(q.exec("SELECT image_path,video_offset_ms FROM feature_image"));
    QVERIFY(q.next());
    QImage saved(q.value(0).toString());
    QCOMPARE(saved.size(),frame.size());
    QVERIFY(saved.pixelColor(0,0).red()>245);
    QCOMPARE(q.value(1).toInt(),750);
    QVERIFY(!q.next());
 }
 void failedDatabaseWriteSurvivesRestartAndReplaysOnce(){
    QTemporaryDir dir;
    auto db=QSqlDatabase::addDatabase("QSQLITE","recovery");db.setDatabaseName(":memory:");QVERIFY(db.open());
    const auto now=QDateTime::currentDateTime();
    const QString path=dir.filePath("kept.mp4");QFile file(path);QVERIFY(file.open(QIODevice::WriteOnly));file.write("video");file.close();
    Video video("kept.mp4",path,1,now,now.addSecs(10),5);
    QString error;
    {
        MediaRecoveryService service(db,dir.filePath("pending"),dir.filePath("images"));
        QVERIFY(!service.submit(video,QString(),0,{}, {},true,error));
        QCOMPARE(QDir(dir.filePath("pending")).entryList({"*.json"},QDir::Files).size(),1);
    }
    QSqlQuery q(db);
    QVERIFY(q.exec("CREATE TABLE video(id INTEGER PRIMARY KEY,video_name TEXT,video_path TEXT UNIQUE,channel_id INTEGER,start_time TEXT,end_time TEXT,file_size INTEGER)"));
    QVERIFY(q.exec("CREATE TABLE monitor_event(video_path TEXT)"));
    for(int i=0;i<20;++i){
        QFile bad(dir.filePath(QString("pending/000%1.json").arg(i,2,10,QChar('0'))));
        QVERIFY(bad.open(QIODevice::WriteOnly));bad.write("not-json");bad.close();
    }
    MediaRecoveryService restarted(db,dir.filePath("pending"),dir.filePath("images"));
    QStringList errors;QCOMPARE(restarted.replay(errors),0);QCOMPARE(errors.size(),20);
    QCOMPARE(restarted.replay(errors),1);
    QCOMPARE(restarted.replay(errors),0);
    QVERIFY(q.exec("SELECT COUNT(*) FROM video"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),1);
    QVERIFY(QFile::exists(path));
 }
};
QTEST_GUILESS_MAIN(MediaRecoveryTests)
#include "tst_media_recovery.moc"
