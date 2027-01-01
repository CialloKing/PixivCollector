#pragma once

#include <QString>
#include <memory>
#include <stdexcept>
#include <sqlite3.h>

class Database
{
public:
    // 早期开发库也用过版本 1，必须同时匹配独立的文件标识。
    static constexpr int applicationId = 0x50435631; // PCV1
    static constexpr int schemaVersion = 1;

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

private:
    std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)> db_;
};

class Query
{
public:
    template<class... Args>
    Query(Database &db, const char *sql, const Args &...args)
        : db_(db), stmt_(nullptr, sqlite3_finalize)
    {
        sqlite3_stmt *stmt = nullptr;
        db.check(sqlite3_prepare_v2(db.handle(), sql, -1, &stmt, nullptr));
        stmt_.reset(stmt);
        (bind(args), ...);
        if (bound_ != sqlite3_bind_parameter_count(stmt))
        {
            throw std::logic_error("SQL 参数数量不符");
        }
    }

    bool next();
    qint64 number(int column = 0) const;
    QString text(int column = 0) const;

private:
    void bind(qint64 value);
    void bind(const QString &value);
    Database &db_;
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt_;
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
