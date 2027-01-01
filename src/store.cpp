#include "store.h"
#include "brand.h"
#include <windows.h>
#include <wincrypt.h>
QByteArray protectBytes(QByteArray source, bool decrypt) {
    DATA_BLOB in{DWORD(source.size()), reinterpret_cast<BYTE *>(source.data())}, out{};
    BOOL ok =
        decrypt ? CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)
                : CryptProtectData(&in, qUtf16Printable(productName), nullptr, nullptr, nullptr,
                                   CRYPTPROTECT_UI_FORBIDDEN, &out);
    if (!ok)
        return {};
    QByteArray result(reinterpret_cast<char *>(out.pbData), int(out.cbData));
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return result;
}
static QJsonObject readObject(QString p) {
    QFile f(p);
    return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject{};
}
QString clockText(qint64 s) {
    s = std::max<qint64>(s, 0);
    return (s >= 3600 ? QString("%1:").arg(s / 3600) : QString()) +
           QString("%1:%2").arg(s / 60 % 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0'));
}
QString safeName(QString s) {
    s.replace(QRegularExpression("[<>:\"/\\\\|?*\\x00-\\x1f]"), "_");
    return s.trimmed().left(120);
}
static QJsonObject readSettings(QString path) {
    QFile f(path);
    QJsonObject values;
    if (!f.open(QIODevice::ReadOnly))
        return values;
    while (!f.atEnd()) {
        QByteArray line = f.readLine().trimmed();
        int eq = line.indexOf('=');
        if (eq < 1 || line.startsWith('#'))
            continue;
        auto key = line.left(eq).trimmed();
        auto value = line.mid(eq + 1).trimmed();
        bool quoted = false, escaped = false;
        for (qsizetype i = 0; i < value.size(); ++i) {
            char c = value[i];
            if (escaped) {
                escaped = false;
                continue;
            }
            if (quoted && c == '\\') {
                escaped = true;
                continue;
            }
            if (c == '"')
                quoted = !quoted;
            else if (c == '#' && !quoted) {
                value.truncate(i);
                break;
            }
        }
        auto arr = QJsonDocument::fromJson("[" + value + "]").array();
        if (arr.size() == 1)
            values[QString::fromUtf8(key)] = arr[0];
    }
    return values;
}
Store::Store(QString overrideRoot) {
    auto exe = QCoreApplication::applicationDirPath();
    portable = QFileInfo::exists(exe + "/portable.flag") || !overrideRoot.isEmpty();
    root = !overrideRoot.isEmpty() ? overrideRoot
           : portable              ? exe + "/data"
                                   : qEnvironmentVariable("APPDATA") + "/" + productName;
    cache = portable ? root + "/cache" : qEnvironmentVariable("LOCALAPPDATA") + "/" + productName + "/cache";
    QDir().mkpath(root + "/auth");
    settings = QFileInfo::exists(root + "/config.toml") ? readSettings(root + "/config.toml")
                                                        : readObject(root + "/config.json");
    settings["schema_version"] = 1;
    cache = settings["cacheDir"].toString(cache);
    QDir().mkpath(cache + "/timeshift");
    recDir = settings["recordDir"].toString(
        portable ? root + "/recordings"
                 : QStandardPaths::writableLocation(QStandardPaths::MoviesLocation) + "/" + productName);
    shotDir = settings["shotDir"].toString(
        portable ? root + "/screenshots"
                 : QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) + "/" + productName);
    accounts = readObject(root + "/auth/accounts.dpapi");
    db = QSqlDatabase::addDatabase("QSQLITE");
    db.setDatabaseName(root + "/library.db");
    if (!db.open())
        throw std::runtime_error("SQLite library unavailable");
    for (const char *s :
         {"PRAGMA journal_mode=WAL", "PRAGMA synchronous=NORMAL", "PRAGMA user_version=1",
          "CREATE TABLE IF NOT EXISTS rooms(id TEXT PRIMARY KEY,title TEXT,uname TEXT,visited INTEGER "
          "DEFAULT 0,favorite INTEGER DEFAULT 0,policy INTEGER DEFAULT 0)",
          "CREATE TABLE IF NOT EXISTS auto_danmaku(id INTEGER PRIMARY KEY AUTOINCREMENT,mode INTEGER NOT NULL,"
          "title TEXT,body TEXT NOT NULL,chars INTEGER NOT NULL,seconds INTEGER NOT NULL,sent INTEGER NOT NULL)",
          "CREATE TABLE IF NOT EXISTS recordings(path TEXT PRIMARY KEY,room TEXT,title TEXT,started "
          "INTEGER,state TEXT)"})
        exec(s);
}
QByteArray Store::encodedSettings() const {
    QByteArray text;
    for (auto it = settings.begin(); it != settings.end(); ++it) {
        auto a = QJsonDocument(QJsonArray{it.value()}).toJson(QJsonDocument::Compact);
        text += it.key().toUtf8() + " = " + a.mid(1, a.size() - 2) + "\n";
    }
    return text;
}
bool Store::save() {
    return disk.writeFileSync(root + "/config.toml", encodedSettings());
}
void Store::set(QString k, QJsonValue v) {
    settings[k] = v;
    disk.writeFile(root + "/config.toml", encodedSettings());
}
bool Store::persistAccounts() {
    return atomicWrite(root + "/auth/accounts.dpapi", QJsonDocument(accounts).toJson());
}
bool Store::selectAccount(Api &api, QString uid) {
    auto a = accounts[uid].toObject();
    auto cookie = protectBytes(QByteArray::fromBase64(a["blob"].toString().toLatin1()), true);
    api.uid = cookie.isEmpty() ? QString() : uid;
    api.uname = a["name"].toString();
    api.cookie = cookie;
    api.mixin.clear();
    set("account", api.uid);
    return !cookie.isEmpty();
}
QVariantList Store::rows(QString sql, QVariantList args) {
    QSqlQuery q(db);
    q.prepare(sql);
    for (auto &a : args)
        q.addBindValue(a);
    QVariantList out;
    if (!q.exec())
        return out;
    while (q.next()) {
        QVariantMap row;
        for (int i = 0; i < q.record().count(); ++i)
            row[q.record().fieldName(i)] = q.value(i);
        out.append(row);
    }
    return out;
}
bool Store::exec(QString sql, QVariantList args) {
    QSqlQuery q(db);
    q.prepare(sql);
    for (auto &a : args)
        q.addBindValue(a);
    return q.exec();
}
QStringList Store::recorded() {
    QStringList s;
    for (auto r : rows("SELECT path FROM recordings ORDER BY started DESC"))
        s << r.toMap()["path"].toString();
    return s;
}
