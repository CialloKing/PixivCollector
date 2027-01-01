#include "Recognition.h"
#include "BatchDownloader.h"

#include <QDir>
#include <QImageReader>
#include <QJsonArray>
#include <stdexcept>

bool validPid(const QString &id)
{
    static const QRegularExpression digits(R"(\A[1-9][0-9]{0,39}\z)");
    return digits.match(id).hasMatch();
}

void Clues::add(const QString &origin, const QString &id, int index)
{
    if (!validPid(id) || index < -1)
    {
        return;
    }
    const QString label = origin + " · PID " + id + (index < 0 ? QString() : QString(" · p%1").arg(index));
    if (!evidence.contains(label))
    {
        evidence << label;
    }
    if ((!pid.isEmpty() && id != pid) || (page >= 0 && index >= 0 && page != index))
    {
        conflict = true;
        return;
    }
    pid = id;
    if (index >= 0)
    {
        page = index;
    }
}

namespace
{
int pageNumber(const QString &text)
{
    bool ok = false;
    const int n = text.toInt(&ok);
    return ok && n >= 0 ? n : -1;
}

void collect(Clues &clues, const QString &source, const QRegularExpressionMatch &match)
{
    if (match.hasMatch())
    {
        clues.add(source, match.captured(1), pageNumber(match.captured(2)));
    }
}
}

QRegularExpression compilePattern(const QString &pattern)
{
    if (pattern.isEmpty())
    {
        return QRegularExpression();
    }
    static const QRegularExpression token(R"(\{([a-z_]+)\})");
    auto rule = pattern;
    if (rule.contains("{id_num}") || rule.contains("{id}"))
    {
        rule.replace("{id_num}", "{pid}").replace("{id}", "{pid}_p{page}");
        rule.replace("{p_num}", "{page}").replace("{p}", "{page}");
        if (!rule.contains("{ext}"))
        {
            rule += ".{ext}";
        }
    }
    auto matches = token.globalMatch(rule);
    QString regex = R"(\A)";
    QStringList fields;
    qsizetype pos = 0;
    while (matches.hasNext())
    {
        const auto match = matches.next();
        const auto name = match.captured(1);
        regex += QRegularExpression::escape(rule.mid(pos, match.capturedStart() - pos));
        if (name == "pid" || name == "page")
        {
            regex += "(?<" + name + ">[0-9]+)";
        }
        else
        {
            regex += "[^/]+?";
        }
        fields << name;
        pos = match.capturedEnd();
    }
    regex += QRegularExpression::escape(rule.mid(pos)) + R"(\z)";
    QRegularExpression result(regex, QRegularExpression::CaseInsensitiveOption);
    if (!fields.contains("pid") || !result.isValid() || fields.size() > 16 || pattern.size() > 512)
    {
        throw std::runtime_error("规则须包含一个 {pid}，{page} 可省略，字段不能重复捕获。");
    }
    return result;
}

bool readName(Clues &clues, const QString &relative, const QRegularExpression &pattern)
{
    const QString file = relative.section('/', -1);
    bool hit = false;
    if (!pattern.pattern().isEmpty())
    {
        const auto match = pattern.match(pattern.pattern().contains('/') ? relative : file);
        if (match.hasMatch() && validPid(match.captured("pid")))
        {
            clues.add("自定义规则", match.captured("pid"), pageNumber(match.captured("page")));
            hit = true;
        }
    }
    const QString stem = file.left(file.lastIndexOf('.'));
    // 扩展模板可将页码直接拼在标题后，标题本身也可能包含 p 和数字。
    static const QRegularExpression named(R"((?:^|[_ -])pid([0-9]+)_.*p([0-9]+)$)",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression numbered(R"((?:^| - )([0-9]+)(?:_p([0-9]+))?$)",
        QRegularExpression::CaseInsensitiveOption);
    // PixivBatchDownloader 默认在 {id} 后追加标题，页号可补零。
    static const QRegularExpression titled(R"(^([0-9]+)_p([0-9]+)-)", QRegularExpression::CaseInsensitiveOption);
    collect(clues, "文件名", titled.match(stem));
    static const QRegularExpression bracket(R"(^\[([0-9]+)\](?:.*_p([0-9]+))?)",
        QRegularExpression::CaseInsensitiveOption);
    collect(clues, "文件名", named.match(stem));
    collect(clues, "文件名", numbered.match(stem));
    collect(clues, "文件名", bracket.match(stem));
    return hit;
}

void Clues::embedded(QImageReader &reader)
{
    static const QRegularExpression origin(
        R"((?:pixiv\.net/(?:[a-z]{2}/)?artworks/|illust_id=|\bpid[ :=_]*|pximg\.net/(?:[^/\s]+/)*)([0-9]+)(?:_p([0-9]+))?)",
        QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : reader.textKeys())
    {
        const auto field = key.toLower();
        const auto value = reader.text(key).trimmed().left(2048);
        if (field == "pid" || field == "illust_id")
        {
            add("内嵌信息", value, -1);
        }
        auto matches = origin.globalMatch(value);
        while (matches.hasNext())
        {
            collect(*this, "内嵌信息", matches.next());
        }
        if (field == "title" && title.isEmpty())
        {
            title = value;
        }
        if ((field == "artist" || field == "author") && artist.isEmpty())
        {
            artist = value;
        }
        if (field == "source" || field == "creation time" || field == "date" || field == "url")
        {
            metadata << key + " · " + value;
        }
    }
}

Sidecar::Sidecar(const QJsonObject &work, int index, const QJsonObject &version)
    : pid(work.value("id").toString()), page(index), title(work.value("title").toString()),
      artist(work.value("artistName").toString()), hash(version.value("sha256").toString().toLower()),
      bytes(version.value("bytes").toInteger(-1)), source(work)
{
}

QJsonObject manifestSource(const QJsonObject &json)
{
    if (json.value("schemaVersion") != 1 || json.value("site") != "pixiv" || !json.value("pages").isArray())
    {
        return QJsonObject();
    }
    if (json.contains("idNum"))
    {
        return BatchDownloader::source(json);
    }
    const auto pid = json.value("id").toString();
    if (!validPid(pid) || (json.contains("pageCount") && json.value("pageCount").toInt() < 1))
    {
        return QJsonObject();
    }
    QJsonObject work;
    const auto artist = json.value("artist").toObject();
    work.insert("artistId", artist.value("id"));
    work.insert("artistName", artist.value("name"));
    static const QStringList fields =
    {
        "id", "title", "tags", "description", "type", "publishedAt", "ai", "pageCount", "bookmarks"
    };
    for (const auto &field : fields)
    {
        work.insert(field, json.value(field));
    }
    return work;
}

void readSidecar(Sidecars &index, const QJsonObject &json, const QString &directory)
{
    const auto work = manifestSource(json);
    const int count = work.value("pageCount").toInt(-1);
    if (work.isEmpty())
    {
        return;
    }
    for (const auto &page : json.value("pages").toArray())
    {
        const int n = page.toObject().value("index").toInt(-1);
        if (n < 0 || (count > 0 && n >= count))
        {
            continue;
        }
        for (const auto &entry : page.toObject().value("versions").toArray())
        {
            const auto obj = entry.toObject();
            QString path = QDir::fromNativeSeparators(obj.value("relativePath").toString());
            if (path.isEmpty() || path.contains(':') || !QDir::isRelativePath(path)
                || path.split('/').contains("..") || path != QDir::cleanPath(path))
            {
                continue;
            }
            if (!path.contains('/') && !directory.isEmpty())
            {
                path.prepend(directory + '/');
            }
            if (path.section('/', 0, -2) != directory && path.contains('/'))
            {
                continue;
            }
            index.insert(path.toCaseFolded(), Sidecar(work, n, obj));
        }
    }
}

void readMatches(Clues &clues, const Sidecars &index, const QString &relative,
                 const QString &hash, qint64 bytes)
{
    for (const auto &entry : index.values(relative.toCaseFolded()))
    {
        if ((!entry.hash.isEmpty() && entry.hash != hash) || (entry.bytes >= 0 && entry.bytes != bytes))
        {
            clues.evidence << "JSON 与文件摘要或大小不符 · PID " + entry.pid;
            clues.conflict = true;
            continue;
        }
        clues.add("JSON", entry.pid, entry.page);
        if (!entry.title.isEmpty())
        {
            clues.title = entry.title;
        }
        if (!entry.artist.isEmpty())
        {
            clues.artist = entry.artist;
        }
        clues.source = entry.source;
        if (!entry.description.isEmpty())
        {
            clues.source.insert("description", entry.description);
            clues.evidence << "TXT · 作品简介";
        }
    }
}
