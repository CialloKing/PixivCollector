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
    const QList<Rule> &rules() const;
    static QString expression(const QList<Rule> &rules);
    static const QMap<QString, QString> &fields();

private:
    using Predicate = std::function<bool(const Card &)>;
    Predicate group(int precedence);
    Predicate term(const Rule &rule);
    bool take(const QString &op);

    QList<Rule> rules_;
    int pos_ = 0;
    int length_ = 0;
    Predicate predicate_;
};
