// 【阅读导引】
// 已封口媒体恢复：先原子落盘待办，再尝试入库；成功才删待办，失败可在以后重放。
// 恢复范围不包含尚未封口且没有清单的损坏视频；数据库句柄仍需在所属线程使用。

#include "mediarecoveryservice.h"
#include "eventservice.h"
#include "videoservice.h"
#include "../model/videomodel.h"
#include "../util/databaseconfig.h"
#include <QSaveFile>
#include <QSqlError>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QUuid>
#include <QJsonDocument>
#include <QJsonArray>
#include <algorithm>
// 构造对象并初始化所需成员；冒号后的初始化列表先于函数体执行。
MediaRecoveryService::MediaRecoveryService(const QSqlDatabase &database,const QString &queue,const QString &images)
 :db(database),queueDirectory(queue),imageDirectory(images){}
// 采样帧先落盘，再发布引用它们的 JSON 清单。
bool MediaRecoveryService::submit(const Video &v,const QString &key,double confidence,const QList<QImage> &frames,const QList<qint64> &offsets,bool complete,QString &error){
    QString manifest;
    return stage(v,key,confidence,frames,offsets,complete,manifest,error) && applyStaged(manifest,error,&frames);
}
bool MediaRecoveryService::stage(const Video &v,const QString &key,double confidence,const QList<QImage> &frames,const QList<qint64> &offsets,bool complete,QString &manifest,QString &error){
    PreparedManifest pending;
    if (!prepare(v,key,confidence,frames,offsets,complete,pending,error) || !pending.publish(error))
        return false;
    manifest=pending.file.fileName();
    return true;
}

MediaRecoveryService::PreparedManifest::~PreparedManifest(){
    for (const auto &path : framePaths) QFile::remove(path);
}

bool MediaRecoveryService::PreparedManifest::publish(QString &error){
    if (!file.commit()) {
        error=file.errorString();
        return false;
    }
    framePaths.clear(); // The published manifest now owns the sidecars.
    return true;
}

bool MediaRecoveryService::prepare(const Video &v,const QString &key,double confidence,
                                  const QList<QImage> &frames,const QList<qint64> &offsets,bool complete,
                                  PreparedManifest &pending,QString &error){
    error.clear();
    QDir directory(queueDirectory);
    if(!directory.mkpath(".")){error="无法创建媒体恢复目录";return false;}
    // Distinct attempts may stage the same video concurrently. Never overwrite another attempt's frames.
    const QString stem="media-"+QUuid::createUuid().toString(QUuid::Id128);
    QJsonArray files,times;
    for (qsizetype i=0;i<frames.size();++i) {
        const QString name=stem+QString(".frame%1.jpg").arg(i);
        QSaveFile jpeg(directory.filePath(name));
        if (!jpeg.open(QIODevice::WriteOnly) || !frames[i].save(&jpeg,"JPG",90) || !jpeg.commit()) {
            error="恢复帧序列保存失败："+name;
            return false;
        }
        pending.framePaths.append(jpeg.fileName());
        files.append(name);
    }
    for (auto offset : offsets) times.append(QString::number(offset));
    QJsonObject object{{"version",2},{"key",key},{"name",v.getVideoName()},{"path",v.getVideoPath()},
        {"channel",v.getChannelId()},{"start",v.getStartTime().toString(Qt::ISODateWithMs)},
        {"end",v.getEndTime().toString(Qt::ISODateWithMs)},{"size",QString::number(v.getFileSize())},
        {"confidence",confidence},{"complete",complete},{"frameFiles",files},{"offsets",times}};
    pending.file.setFileName(directory.filePath(stem+".json"));
    const auto bytes=QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (!pending.file.open(QIODevice::WriteOnly) || pending.file.write(bytes)!=bytes.size()) {
        error=pending.file.errorString();
        return false;
    }
    return true;
}

bool MediaRecoveryService::applyStaged(const QString &manifest,QString &error,const QList<QImage> *frames){
    QFile file(manifest);
    if(!file.open(QIODevice::ReadOnly)){error=file.errorString();return false;}
    QJsonParseError parse;const auto document=QJsonDocument::fromJson(file.readAll(),&parse);file.close();
    if(parse.error!=QJsonParseError::NoError||!document.isObject()){error="恢复清单损坏："+manifest;return false;}
    const auto object=document.object();
    const int version=object["version"].toInt();
    QStringList framePaths;
    if (version==2) {
        const QFileInfo info(manifest);
        if (!object["frameFiles"].isArray()) {error="恢复清单缺少采样帧列表";return false;}
        for (const auto &value : object["frameFiles"].toArray()) {
            const QString expected=info.completeBaseName()+QString(".frame%1.jpg").arg(framePaths.size());
            if (value.toString()!=expected) {error="恢复清单中的采样帧文件名无效";return false;}
            framePaths.append(info.dir().filePath(expected));
        }
    } else if (version!=1) {
        error="不支持的恢复清单版本";
        return false;
    }
    if(!apply(object,framePaths,error,frames))return false;
    if(!QFile::remove(manifest)){error="媒体已入库，但恢复清单未能移除";return false;}
    QStringList failed;
    for (const auto &path : framePaths)
        if (QFile::exists(path) && !QFile::remove(path)) failed.append(path);
    if (!failed.isEmpty()) {error="媒体已入库，但恢复帧未能移除："+failed.join(", ");return false;}
    return true;
}
bool MediaRecoveryService::apply(const QJsonObject &o,const QStringList &framePaths,QString &error,
                                 const QList<QImage> *originalFrames){
    Video video(o["name"].toString(),o["path"].toString(),o["channel"].toInt(),
        QDateTime::fromString(o["start"].toString(),Qt::ISODateWithMs),QDateTime::fromString(o["end"].toString(),Qt::ISODateWithMs),o["size"].toString().toLongLong());
    if(!QFileInfo::exists(video.getVideoPath())){error="恢复录像文件不存在："+video.getVideoPath();return false;}
    if(!DatabaseConfig::ensureConnected(db)){error=db.lastError().text();return false;}
    if(o["key"].toString().isEmpty()){
        VideoModel model(db);VideoRecord existing;
        if(model.findByPath(video.getVideoPath(),existing))return true;
        VideoService service(db);return service.saveVideo(video,error);
    }
    QList<QImage> frames;
    if (originalFrames) frames=*originalFrames;
    else if (o["version"].toInt()==1) {
        for(const auto &value:o["frames"].toArray())
            frames<<QImage::fromData(QByteArray::fromBase64(value.toString().toLatin1()),"PNG");
    } else {
        for (const auto &path : framePaths) {
            QImage image(path,"JPG");
            if (image.isNull()) {error="无法读取恢复采样帧："+path;return false;}
            frames.append(image);
        }
    }
    QList<qint64> offsets;
    for(const auto &value:o["offsets"].toArray())offsets<<value.toString().toLongLong();
    EventService service(db,imageDirectory);
    return service.save(o["key"].toString(),video,o["confidence"].toDouble(),frames,offsets,o["complete"].toBool(),error);
}

// Snapshot candidates before doing any SQL so new submissions cannot be replayed ahead of their queue entry.
QStringList MediaRecoveryService::nextManifests(int limit){
    QDir directory(queueDirectory);
    if (limit < 1) return {};
    QStringList names=directory.entryList({"*.json"},QDir::Files,QDir::Name);
    QFile cursor(directory.filePath(".cursor"));
    QString last;
    if(cursor.open(QIODevice::ReadOnly)){last=QString::fromUtf8(cursor.readAll());cursor.close();}
    const auto after=std::upper_bound(names.begin(),names.end(),last);
    std::rotate(names.begin(),after,names.end());
    names=names.mid(0,limit);
    if (!names.isEmpty()) {
        QSaveFile nextCursor(cursor.fileName());
        if(nextCursor.open(QIODevice::WriteOnly)){nextCursor.write(names.last().toUtf8());nextCursor.commit();}
    }
    for (auto &name : names) name=directory.filePath(name);
    return names;
}

int MediaRecoveryService::replay(QStringList &errors,int limit){
    errors.clear();
    int count=0;
    for(const auto &path : nextManifests(limit)){
        QString error;
        if (applyStaged(path,error)) ++count;
        else errors.append(error);
    }
    return count;
}
