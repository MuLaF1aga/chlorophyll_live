#pragma once
#include <QStringList>
#include <QMetaType>

struct Plan {
    QStringList urls;
    QList<int> qualities;
    int qn = 0;
    QString codec;
    bool hls = false;
};
Q_DECLARE_METATYPE(Plan)
