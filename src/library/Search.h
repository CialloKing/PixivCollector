#pragma once

#include "Library.h"
#include <functional>

struct Rule
{
    QString field;
    QString value;
    int offset = 0;
};

class Search
{
public:
    explicit Search(const QString &expression);
    bool matches(const Card &card) const;
    QString exactPid() const;
    const QString &requiredText() const
    {
        return required_;
    }
    const QList<Rule> &rules() const;
    static QString expression(const QList<Rule> &rules);
    static const QMap<QString, QString> &fields();

private:
    using Predicate = std::function<bool(const Card &)>;
    Predicate group(int precedence, QString &required);
    Predicate term(const Rule &rule);
    bool take(const QString &op);

    QList<Rule> rules_;
    int pos_ = 0;
    int length_ = 0;
    QString required_;
    Predicate predicate_;
};

class GalleryIndex
{
public:
    explicit GalleryIndex(Library &library) : library_(library)
    {
    }
    const Gallery &catalog();
    Gallery select(const QString &scope, const QString &text, int order);
    void invalidate()
    {
        revision_ = -1;
    }
    bool empty() const
    {
        return catalog_.cards.isEmpty();
    }

private:
    Library &library_;
    Gallery catalog_;
    QStringList documents_;
    QHash<QString, qsizetype> pidIndex_;
    QList<qint64> offline_;
    qint64 revision_ = -1;
    bool hasHidden_ = false;
};
