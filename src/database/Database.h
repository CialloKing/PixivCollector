#pragma once

#include <QString>
#include <memory>
#include <stdexcept>
#include <vector>
#include <sqlite3.h>

class QJsonDocument;

class Database
{
public:
    class FormatError : public std::runtime_error
    {
    public:
        using std::runtime_error::runtime_error;
    };

    explicit Database(const QString &path, bool create = false, bool readOnly = false);
    void initialize();
    void copyTo(const QString &path);
    void script(const char *sql);
    sqlite3 *handle() const
    {
        return db_.get();
    }
    void check(int result) const;
    void enableStatementCache();

private:
    friend class Query;
    using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
    Statement prepare(const char *sql);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)> db_;
    std::vector<Statement> idle_;
};

class Query
{
public:
    template<class... Args>
    Query(Database &db, const char *sql, const Args &...args)
        : db_(db), stmt_(db.prepare(sql))
    {
        (bind(args), ...);
        if (bound_ != sqlite3_bind_parameter_count(stmt_.get()))
        {
            throw std::logic_error("SQL 参数数量不符");
        }
    }
    ~Query();

    bool next();
    qint64 number(int column = 0) const;
    QString text(int column = 0) const;
    QJsonDocument json(int column = 0) const;

private:
    void bind(qint64 value);
    void bind(const QString &value);
    Database &db_;
    Database::Statement stmt_;
    int bound_ = 0;
};

class Transaction
{
public:
    explicit Transaction(Database &db);
    ~Transaction();
    void commit();

private:
    Database &db_;
    bool active_ = true;
};
