#pragma once
#include <QtCore>
#include <QtSql>
#include "api.h"
QByteArray protectBytes(QByteArray data, bool decrypt);
QString clockText(qint64 sec);
QString safeName(QString name);
class Store {
  public:
    DiskWorker disk;
    QString root, cache, recDir, shotDir;
    QJsonObject settings, accounts;
    QSqlDatabase db;
    bool portable = false;
    Store(QString overrideRoot = {});
    bool save();
    void set(QString key, QJsonValue v);
    QVariantList rows(QString sql, QVariantList args = {});
    bool exec(QString sql, QVariantList args = {});
    bool persistAccounts();
    bool selectAccount(Api &api, QString uid);
    QStringList recorded();
  private:
    QByteArray encodedSettings() const;
};
