#include "story_import.h"
#include <QFileInfo>
#include <QStringDecoder>
#include <QTextDocumentFragment>
#include <QXmlStreamReader>
#include <QtCore/private/qzipreader_p.h>
#include <algorithm>
#include <windows.h>

namespace {
constexpr qint64 textLimit = 4 * 1024 * 1024;
constexpr qint64 docxLimit = 16 * 1024 * 1024;

QString decodeText(const QByteArray &bytes, QString &error) {
    const auto bom = QStringConverter::encodingForData(bytes);
    QStringDecoder decoder(bom.value_or(QStringConverter::Utf8), QStringConverter::Flag::Stateless);
    QString text = decoder.decode(bytes);
    if (decoder.hasError()) {
        // Older Chinese Windows editors save GBK without a BOM. GB18030 also covers GBK.
        constexpr UINT gb18030 = 54936;
        text.resize(bytes.size());
        const int length = bom ? 0 : MultiByteToWideChar(gb18030, MB_ERR_INVALID_CHARS, bytes.constData(),
            int(bytes.size()), reinterpret_cast<wchar_t *>(text.data()), int(text.size()));
        if (!length) {
            error = "无法识别文档编码，请另存为 UTF-8 后重试";
            return {};
        }
        text.truncate(length);
    }
    if (!text.isValidUtf16() || std::any_of(text.cbegin(), text.cend(), [](QChar c) {
            return c.category() == QChar::Other_Control && !c.isSpace();
        })) {
        error = "文档含有无效字符，请检查文件格式和编码";
        return {};
    }
    return text.replace("\r\n", "\n").replace('\r', '\n');
}

QByteArray wordDocument(QFile &file, QString &error) {
    // Only read the main document in memory. Ignore media, headers and external links.
    QZipReader zip(&file);
    const QString part = "word/document.xml";
    for (const auto &entry : zip.fileInfoList()) {
        if (entry.filePath != part)
            continue;
        if (entry.size > docxLimit) {
            error = "DOCX 正文过大，请拆分后导入";
            return {};
        }
        if (entry.size <= 0)
            return {};
        const auto xml = zip.fileData(part);
        return xml.size() == entry.size ? xml : QByteArray();
    }
    return {};
}

QString readWordBody(QFile &file, QString &error) {
    error = "无法读取 DOCX 正文，请检查文件是否损坏或加密";
    const auto xml = wordDocument(file, error);
    if (xml.isEmpty())
        return {};
    QXmlStreamReader reader(xml);
    QString text;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isDTD())
            return {};
        if (reader.namespaceUri() != u"http://schemas.openxmlformats.org/wordprocessingml/2006/main" &&
            reader.namespaceUri() != u"http://purl.oclc.org/ooxml/wordprocessingml/main")
            continue;
        if (reader.isEndElement() && reader.name() == u"p")
            text += '\n';
        if (!reader.isStartElement())
            continue;
        if (reader.name() == u"t")
            text += reader.readElementText();
        else if (reader.name() == u"br" || reader.name() == u"cr")
            text += '\n';
        else if (reader.name() == u"tab")
            text += '\t';
    }
    if (reader.hasError())
        return {};
    error.clear();
    if (text.endsWith('\n'))
        text.chop(1);
    return text;
}
}

QString readStoryFile(const QString &path, QString &error) {
    error.clear();
    const auto suffix = QFileInfo(path).suffix().toLower();
    const bool word = suffix == "docx";
    const bool markdown = suffix == "md" || suffix == "markdown";
    if (!word && !markdown && suffix != "txt") {
        error = "请选择 TXT、Markdown 或 DOCX 文件";
        return {};
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = "无法打开文件，请检查文件路径和读取权限";
        return {};
    }
    if (file.size() > (word ? docxLimit : textLimit)) {
        error = word ? "DOCX 文件超过 16 MiB，请拆分后导入" : "文本文件超过 4 MiB，请拆分后导入";
        return {};
    }
    QString text;
    if (word) {
        text = readWordBody(file, error);
    } else {
        const auto data = file.read(textLimit + 1);
        if (file.error() != QFile::NoError || data.size() != file.size() || data.size() > textLimit) {
            error = "读取文件失败，请重试";
            return {};
        }
        text = decodeText(data, error);
        if (markdown && error.isEmpty()) {
            // Preserve source lines as hard breaks for line-by-line sending.
            text.replace("\n", "  \n");
            text = QTextDocumentFragment::fromMarkdown(text, {QTextDocument::MarkdownDialectGitHub,
                                                              QTextDocument::MarkdownNoHTML}).toPlainText();
            text.remove(QChar::ObjectReplacementCharacter);
        }
    }
    if (error.isEmpty() && text.trimmed().isEmpty())
        error = "文档中没有可导入的正文";
    return error.isEmpty() ? text : QString();
}
