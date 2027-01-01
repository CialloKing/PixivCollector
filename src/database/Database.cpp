#include "Database.h"

#include <QFileInfo>
#include <QJsonDocument>
#include <QUuid>
#include <cstring>

namespace
{
constexpr int applicationId = 0x50435631; // PCV1
constexpr int schemaVersion = 1;

// 拆分字面量以适应 MSVC 长度限制，建库时整段 SQL 在同一个事务内执行。
constexpr auto schema = R"(
    CREATE TABLE library(uuid TEXT PRIMARY KEY, clean_exit INTEGER NOT NULL);
    CREATE TABLE library_root(
        id INTEGER PRIMARY KEY, path TEXT NOT NULL UNIQUE, identity TEXT NOT NULL UNIQUE,
        pattern TEXT NOT NULL, writable INTEGER NOT NULL DEFAULT 0, last_success INTEGER);
    CREATE UNIQUE INDEX default_root ON library_root(writable) WHERE writable = 1;
    CREATE TABLE work(
        id INTEGER PRIMARY KEY, site TEXT NOT NULL, external_id TEXT NOT NULL,
        added_at INTEGER NOT NULL, artist_id TEXT, UNIQUE(site, external_id));
    CREATE INDEX work_order ON work(added_at, id);
    CREATE TABLE page(
        work_id INTEGER REFERENCES work NOT NULL, page_no INTEGER NOT NULL CHECK(page_no >= 0),
        PRIMARY KEY(work_id, page_no));
    CREATE TABLE blob_content(
        id INTEGER PRIMARY KEY, sha256 TEXT NOT NULL, bytes INTEGER NOT NULL,
        format TEXT NOT NULL, width INTEGER NOT NULL, height INTEGER NOT NULL,
        UNIQUE(sha256, bytes));
    CREATE TABLE file_location(
        id INTEGER PRIMARY KEY, root_id INTEGER REFERENCES library_root NOT NULL,
        path TEXT NOT NULL, path_key TEXT NOT NULL, stamp TEXT NOT NULL, sidecar TEXT NOT NULL,
        content_id INTEGER REFERENCES blob_content NOT NULL, work_id INTEGER REFERENCES work NOT NULL,
        page_no INTEGER, evidence TEXT NOT NULL, manual INTEGER NOT NULL DEFAULT 0,
        title TEXT NOT NULL, artist TEXT NOT NULL, metadata TEXT NOT NULL,
        seen INTEGER NOT NULL DEFAULT 0, status TEXT NOT NULL DEFAULT 'ok',
        UNIQUE(root_id, path_key), FOREIGN KEY(work_id, page_no) REFERENCES page);
    CREATE INDEX work_files ON file_location(work_id, page_no);
    CREATE INDEX content_files ON file_location(content_id);

    CREATE TABLE hash_candidate(
        file_id INTEGER PRIMARY KEY REFERENCES file_location,
        pid TEXT NOT NULL, evidence TEXT NOT NULL);
    CREATE TABLE scan_run(
        root_id INTEGER PRIMARY KEY REFERENCES library_root, generation INTEGER NOT NULL,
        state TEXT NOT NULL, full_scan INTEGER NOT NULL DEFAULT 0, message TEXT NOT NULL DEFAULT '');

    CREATE TABLE source_info(
        work_id INTEGER PRIMARY KEY REFERENCES work ON DELETE CASCADE,
        data TEXT NOT NULL, past_tags TEXT NOT NULL DEFAULT '[]');
    CREATE TABLE local_work(
        work_id INTEGER PRIMARY KEY REFERENCES work ON DELETE CASCADE,
        data TEXT NOT NULL, revision INTEGER NOT NULL);
    CREATE TABLE dictionary(original TEXT PRIMARY KEY, translation TEXT NOT NULL, aliases TEXT NOT NULL);
    CREATE TABLE smart_collection(name TEXT PRIMARY KEY, expression TEXT NOT NULL);
    CREATE TABLE file_operation(
        id INTEGER PRIMARY KEY, file_id INTEGER NOT NULL REFERENCES file_location,
        source TEXT NOT NULL,target TEXT NOT NULL,hash TEXT NOT NULL,state TEXT NOT NULL);

    -- 便携库只保存身份和选择。登录状态必须在本机重新验证。
    CREATE TABLE account(
        uid TEXT PRIMARY KEY NOT NULL, name TEXT NOT NULL, profile TEXT NOT NULL UNIQUE,
        verified_at INTEGER NOT NULL, selected INTEGER NOT NULL DEFAULT 0);
    CREATE UNIQUE INDEX current_account ON account(selected) WHERE selected=1;
    CREATE TABLE account_work(
        uid TEXT NOT NULL REFERENCES account, work_id INTEGER NOT NULL REFERENCES work,
        bookmarked INTEGER, PRIMARY KEY(uid,work_id));
    CREATE TABLE account_artist(
        uid TEXT NOT NULL REFERENCES account, artist TEXT NOT NULL, following INTEGER NOT NULL,
        PRIMARY KEY(uid,artist));
    CREATE TABLE work_origin(
        uid TEXT NOT NULL, work_id INTEGER NOT NULL, kind TEXT NOT NULL,
        first_seen INTEGER NOT NULL, last_seen INTEGER NOT NULL, PRIMARY KEY(uid,work_id,kind),
        FOREIGN KEY(uid,work_id) REFERENCES account_work);
    CREATE INDEX origins_by_work ON work_origin(work_id,uid);
)"
R"(
    CREATE TABLE task_run(
        id INTEGER PRIMARY KEY, uid TEXT NOT NULL REFERENCES account, entry TEXT NOT NULL,
        root_id INTEGER REFERENCES library_root, snapshot TEXT NOT NULL, created INTEGER NOT NULL,
        phase TEXT NOT NULL, paused INTEGER NOT NULL DEFAULT 0, priority INTEGER NOT NULL,
        rate INTEGER NOT NULL, cursor INTEGER NOT NULL DEFAULT 0, complete INTEGER NOT NULL DEFAULT 0,
        message TEXT NOT NULL DEFAULT '', attempts INTEGER NOT NULL DEFAULT 0, wake INTEGER NOT NULL DEFAULT 0);
    CREATE TABLE discovery(
        run INTEGER NOT NULL REFERENCES task_run, pid TEXT NOT NULL, position INTEGER NOT NULL,
        state TEXT NOT NULL DEFAULT 'pending', detail TEXT NOT NULL DEFAULT '', message TEXT NOT NULL DEFAULT '',
        PRIMARY KEY(run,pid));
    CREATE INDEX pending_work ON discovery(run,state,position);
    CREATE TABLE task_page(
        id INTEGER PRIMARY KEY, run INTEGER NOT NULL, pid TEXT NOT NULL, page INTEGER NOT NULL,
        data TEXT NOT NULL, target TEXT NOT NULL, reason TEXT NOT NULL, selected INTEGER NOT NULL,
        state TEXT NOT NULL, message TEXT NOT NULL DEFAULT '', attempts INTEGER NOT NULL DEFAULT 0,
        wake INTEGER NOT NULL DEFAULT 0, part TEXT NOT NULL UNIQUE, digest TEXT NOT NULL DEFAULT '',
        received INTEGER NOT NULL DEFAULT 0,
        UNIQUE(run,pid,page), FOREIGN KEY(run,pid) REFERENCES discovery);
    CREATE INDEX pending_page ON task_page(run,state,wake);
    CREATE TABLE original(
        work_id INTEGER NOT NULL, page_no INTEGER NOT NULL, version TEXT NOT NULL,
        file_id INTEGER NOT NULL REFERENCES file_location, content_id INTEGER NOT NULL REFERENCES blob_content,
        preferred INTEGER NOT NULL DEFAULT 0,
        PRIMARY KEY(work_id,page_no,version), FOREIGN KEY(work_id,page_no) REFERENCES page);
    CREATE TABLE manifest(
        work_id INTEGER PRIMARY KEY REFERENCES work, root_id INTEGER NOT NULL REFERENCES library_root,
        path TEXT NOT NULL, hash TEXT NOT NULL DEFAULT '');
    CREATE TABLE download_setting(key TEXT PRIMARY KEY, value TEXT NOT NULL);
    CREATE TABLE task_artist(
        run INTEGER NOT NULL REFERENCES task_run, uid TEXT NOT NULL, name TEXT NOT NULL, PRIMARY KEY(run,uid));

    CREATE UNIQUE INDEX preferred_original ON original(work_id,page_no) WHERE preferred=1;
    -- 入口、账号、范围和规则固定在计划内。修改周期不会清空范围内的核对记录。
    CREATE TABLE task_plan(
        id INTEGER PRIMARY KEY, uid TEXT NOT NULL REFERENCES account, entry TEXT NOT NULL,
        root_id INTEGER REFERENCES library_root, snapshot TEXT NOT NULL, created INTEGER NOT NULL,
        trigger TEXT NOT NULL, expression TEXT NOT NULL, zone TEXT NOT NULL,
        next_due INTEGER NOT NULL, full_due INTEGER NOT NULL DEFAULT 0,
        paused INTEGER NOT NULL DEFAULT 0, cancelled INTEGER NOT NULL DEFAULT 0,
        artist TEXT NOT NULL DEFAULT '', folder TEXT NOT NULL DEFAULT '', note TEXT NOT NULL DEFAULT '');
    CREATE UNIQUE INDEX subscribed ON task_plan(uid,artist) WHERE artist<>'' AND cancelled=0;
    CREATE TABLE plan_run(
        run INTEGER PRIMARY KEY REFERENCES task_run, plan INTEGER NOT NULL REFERENCES task_plan, kind TEXT NOT NULL);
    CREATE INDEX plan_history ON plan_run(plan,run);
    CREATE TABLE plan_item(
        plan INTEGER NOT NULL REFERENCES task_plan, pid TEXT NOT NULL, last_run INTEGER NOT NULL REFERENCES task_run,
        missing INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(plan,pid));
    CREATE TABLE reevaluation(
        origin INTEGER NOT NULL, pid TEXT NOT NULL, due INTEGER NOT NULL, reason TEXT NOT NULL,
        state TEXT NOT NULL DEFAULT 'waiting', active INTEGER REFERENCES task_run,
        nominal INTEGER NOT NULL DEFAULT 0,
        PRIMARY KEY(origin,pid), FOREIGN KEY(origin,pid) REFERENCES discovery);
    CREATE INDEX due_review ON reevaluation(state,due);
    CREATE INDEX running_review ON reevaluation(active);
    CREATE INDEX active_run ON task_run(phase,paused);

    -- 路径保留扫描时的识别依据。关联可单独移出，不把其他 PID 的标题改成主文件标题。
    CREATE TABLE file_ref(
        file_id INTEGER NOT NULL REFERENCES file_location ON DELETE CASCADE,
        work_id INTEGER NOT NULL REFERENCES work, page INTEGER NOT NULL CHECK(page>=-1),
        active INTEGER NOT NULL DEFAULT 1, title TEXT NOT NULL DEFAULT '', artist TEXT NOT NULL DEFAULT '',
        PRIMARY KEY(file_id,work_id,page));
    CREATE INDEX refs_by_work ON file_ref(work_id,page,file_id) WHERE active=1;
    CREATE TRIGGER file_added AFTER INSERT ON file_location BEGIN
        INSERT INTO file_ref(file_id,work_id,page) VALUES(new.id,new.work_id,coalesce(new.page_no,-1));
    END;
    -- 同一路径的新内容不继承共享或移出决定。普通复扫保留原决定。
    CREATE TRIGGER file_changed BEFORE UPDATE OF work_id,page_no,content_id ON file_location
    WHEN old.content_id<>new.content_id OR old.work_id<>new.work_id OR old.page_no IS NOT new.page_no BEGIN
        DELETE FROM file_ref WHERE file_id=old.id AND
            (old.content_id<>new.content_id OR (work_id=old.work_id AND page=coalesce(old.page_no,-1)));
        INSERT OR IGNORE INTO file_ref(file_id,work_id,page) VALUES(new.id,new.work_id,coalesce(new.page_no,-1));
    END;
    -- 仅在路径和共享引用都解除后，才可释放临时本地身份。
    CREATE TRIGGER release_local AFTER UPDATE OF work_id ON file_location
    WHEN old.work_id<>new.work_id BEGIN
        DELETE FROM work WHERE id=old.work_id AND site='local'
            AND NOT EXISTS(SELECT 1 FROM file_location WHERE work_id=old.work_id)
            AND NOT EXISTS(SELECT 1 FROM file_ref WHERE work_id=old.work_id);
    END;
    CREATE INDEX versions_by_file ON original(file_id);
    CREATE TABLE exclusion(
        kind TEXT NOT NULL, value TEXT NOT NULL, page INTEGER NOT NULL DEFAULT -1,
        PRIMARY KEY(kind,value,page));
    CREATE TABLE fingerprint(
        content_id INTEGER NOT NULL REFERENCES blob_content, algorithm TEXT NOT NULL,
        hash INTEGER NOT NULL, PRIMARY KEY(content_id,algorithm));
    CREATE TABLE similarity_review(
        a INTEGER NOT NULL REFERENCES blob_content,b INTEGER NOT NULL REFERENCES blob_content,
        algorithm TEXT NOT NULL,distance INTEGER NOT NULL,decision TEXT NOT NULL,reviewed INTEGER NOT NULL,
        PRIMARY KEY(a,b,algorithm), CHECK(a<b));
)"
R"(
    CREATE TABLE availability(
        id INTEGER PRIMARY KEY, work_id INTEGER NOT NULL REFERENCES work,
        uid TEXT NOT NULL REFERENCES account, checked INTEGER NOT NULL,
        state TEXT NOT NULL, evidence TEXT NOT NULL);
    CREATE INDEX checks_by_account ON availability(uid,work_id,id DESC);
    -- 第三方图片和派生版本不能进入 original，也不能参与补页判断。
    CREATE TABLE media(
        id INTEGER PRIMARY KEY, work_id INTEGER NOT NULL REFERENCES work,
        page INTEGER NOT NULL CHECK(page>=0), kind TEXT NOT NULL CHECK(kind IN ('backup','ugoira','export')),
        parent INTEGER REFERENCES media, root_id INTEGER REFERENCES library_root,
        path TEXT NOT NULL, stamp TEXT NOT NULL, sha256 TEXT NOT NULL, bytes INTEGER NOT NULL,
        width INTEGER NOT NULL, height INTEGER NOT NULL, details TEXT NOT NULL,
        preferred INTEGER NOT NULL DEFAULT 0, created INTEGER NOT NULL,
        CHECK((kind='export')=(parent IS NOT NULL)),
        CHECK(kind='export' OR root_id IS NOT NULL));
    CREATE INDEX media_by_work ON media(work_id,kind,page,id);
    CREATE UNIQUE INDEX preferred_media ON media(work_id,kind,page) WHERE preferred=1;

    CREATE TABLE command_log(
        request TEXT PRIMARY KEY, digest TEXT NOT NULL, started INTEGER NOT NULL, result TEXT NOT NULL DEFAULT '');
    CREATE TABLE inspection(
        id INTEGER PRIMARY KEY, started INTEGER NOT NULL, state TEXT NOT NULL,
        deep INTEGER NOT NULL, manual INTEGER NOT NULL, rate INTEGER NOT NULL);
    CREATE TABLE inspection_item(
        id INTEGER PRIMARY KEY, run INTEGER NOT NULL REFERENCES inspection ON DELETE CASCADE,
        kind TEXT NOT NULL, item INTEGER NOT NULL, work INTEGER NOT NULL DEFAULT 0, page INTEGER NOT NULL DEFAULT -1,
        status TEXT NOT NULL DEFAULT '', detail TEXT NOT NULL DEFAULT '');
    CREATE INDEX inspection_queue ON inspection_item(run,status,id);
    CREATE TABLE visit(work_id INTEGER PRIMARY KEY REFERENCES work ON DELETE CASCADE, viewed INTEGER NOT NULL);
    CREATE TABLE relocation(
        id INTEGER PRIMARY KEY, source INTEGER NOT NULL REFERENCES library_root,
        destination TEXT NOT NULL, moving INTEGER NOT NULL,
        state TEXT NOT NULL, UNIQUE(source,destination,moving));

    -- 独立扫描和下载连接也会写入，汇总失效必须和业务变更一起提交或回滚。
    CREATE TABLE gallery_dirty(work_id INTEGER PRIMARY KEY);
    CREATE TABLE gallery_root(root_id INTEGER PRIMARY KEY, offline INTEGER, state TEXT, generation INTEGER);
    CREATE TABLE gallery_group(
        work_id INTEGER PRIMARY KEY, count_files INTEGER, pages INTEGER, pending INTEGER,
        total INTEGER, highest INTEGER, present INTEGER, title TEXT, artist TEXT,
        cover INTEGER, page INTEGER);
    CREATE INDEX location_stamp ON file_location(stamp);
    CREATE TRIGGER ref_insert AFTER INSERT ON file_ref BEGIN
        INSERT INTO gallery_dirty VALUES(new.work_id) ON CONFLICT DO NOTHING;
    END;
    CREATE TRIGGER ref_delete AFTER DELETE ON file_ref BEGIN
        INSERT INTO gallery_dirty VALUES(old.work_id) ON CONFLICT DO NOTHING;
    END;
    CREATE TRIGGER ref_update AFTER UPDATE ON file_ref BEGIN
        INSERT INTO gallery_dirty VALUES(old.work_id),(new.work_id) ON CONFLICT DO NOTHING;
    END;
    CREATE TRIGGER original_insert AFTER INSERT ON original WHEN new.preferred BEGIN
        INSERT INTO gallery_dirty VALUES(new.work_id) ON CONFLICT DO NOTHING;
    END;
    CREATE TRIGGER original_delete AFTER DELETE ON original WHEN old.preferred BEGIN
        INSERT INTO gallery_dirty VALUES(old.work_id) ON CONFLICT DO NOTHING;
    END;
    CREATE TRIGGER original_update AFTER UPDATE ON original WHEN old.preferred OR new.preferred BEGIN
        INSERT INTO gallery_dirty VALUES(old.work_id),(new.work_id) ON CONFLICT DO NOTHING;
    END;
)";

qint64 scalar(Database &db, const char *sql)
{
    Query query(db, sql);
    if (!query.next())
    {
        throw std::runtime_error("图库缺少必要记录。");
    }
    return query.number();
}

bool needsSchema(Database &db, bool create)
{
    const auto app = scalar(db, "PRAGMA application_id");
    const auto version = scalar(db, "PRAGMA user_version");
    if (app == applicationId && version == schemaVersion)
    {
        return false;
    }
    if (create && app == 0 && version == 0 && !Query(db, "SELECT 1 FROM sqlite_schema").next())
    {
        return true;
    }
    throw Database::FormatError("无法识别图库格式，请选择有效的 PixivCollector 图库或新建图库。");
}

void verify(Database &db)
{
    Query check(db, "PRAGMA quick_check");
    if (!check.next() || check.text() != "ok" || Query(db, "PRAGMA foreign_key_check").next())
    {
        throw std::runtime_error("图库完整性检查失败，请保留现场并恢复备份。");
    }
}

void trackGallery(Database &db)
{
    // 仅当上次汇总区分「未核实」时，单独推进 seen 才会改变可用性。目录状态变化由 changed_root 处理。
    db.script(R"(
        DROP TRIGGER IF EXISTS location_update;
        CREATE TRIGGER IF NOT EXISTS location_summary AFTER UPDATE OF title,artist,status,seen,root_id,content_id,stamp
        ON file_location WHEN old.title<>new.title OR old.artist<>new.artist OR old.status<>new.status
            OR old.root_id<>new.root_id OR old.content_id<>new.content_id OR old.stamp<>new.stamp
            OR (old.seen<>new.seen AND EXISTS(
                SELECT 1 FROM gallery_root WHERE root_id=new.root_id AND state NOT IN ('ready','new')))
        BEGIN
            INSERT INTO gallery_dirty SELECT work_id FROM file_ref WHERE file_id=new.id ON CONFLICT DO NOTHING;
        END;
    )");
    // 连接间共享同一个版本号，和业务事务一起提交或回滚。浏览历史、队列进度和设置不影响卡片。
    db.script(R"(
        CREATE TABLE IF NOT EXISTS gallery_revision(id INTEGER PRIMARY KEY CHECK(id=1), value INTEGER NOT NULL);
        INSERT OR IGNORE INTO gallery_revision VALUES(1,0);
    )");
    const QByteArray tables[] =
    {
        "work", "source_info", "local_work", "dictionary", "library_root", "scan_run",
        "media", "account", "account_work", "account_artist", "work_origin", "bookmark_item",
        "file_ref", "file_location", "original"
    };
    const QByteArray actions[] =
    {
        "INSERT", "UPDATE", "DELETE"
    };
    for (const auto &table : tables)
    {
        for (const auto &action : actions)
        {
            db.script(("CREATE TRIGGER IF NOT EXISTS gallery_" + table + "_" + action
                + " AFTER " + action + " ON " + table
                + " BEGIN UPDATE gallery_revision SET value=value+1; END").constData());
        }
    }
    // 新内容通过文件引用进入图库。不要跟踪 gallery_dirty 等派生表，读取图库本身也会重算它们。
    db.script(R"(
        CREATE TRIGGER IF NOT EXISTS gallery_content_update AFTER UPDATE ON blob_content BEGIN
            UPDATE gallery_revision SET value=value+1;
        END;
    )");
}
}

Database::Database(const QString &path, bool create, bool readOnly)
    : db_(nullptr, sqlite3_close_v2)
{
    sqlite3 *db = nullptr;
    const int flags = readOnly ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE | (create ? SQLITE_OPEN_CREATE : 0);
    const int result = sqlite3_open_v2(path.toUtf8().constData(), &db, flags, nullptr);
    db_.reset(db);
    check(result);
    check(sqlite3_busy_timeout(db, 3000));
    script("PRAGMA foreign_keys=ON; PRAGMA trusted_schema=OFF;");
    // 拒绝打开时保留已有 WAL，未带日志的库则让 SQLite 清理本次读取产生的空日志。
    const bool hasWal = QFileInfo::exists(path + "-wal");
    check(sqlite3_db_config(db, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, int(hasWal), nullptr));
    needsSchema(*this, create && !readOnly);
    check(sqlite3_db_config(db, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 0, nullptr));
}

void Database::check(int result) const
{
    if (result != SQLITE_OK)
    {
        throw std::runtime_error(sqlite3_errmsg(handle()));
    }
}

void Database::script(const char *sql)
{
    check(sqlite3_exec(handle(), sql, nullptr, nullptr, nullptr));
}

void Database::copyTo(const QString &path)
{
    // WAL 中可能还有尚未写回主文件的事务。
    if (QFileInfo::exists(path))
    {
        throw std::runtime_error("快照目标已存在。");
    }
    Database copy(path, true);
    auto *backup = sqlite3_backup_init(copy.handle(), "main", handle(), "main");
    if (!backup)
    {
        throw std::runtime_error(sqlite3_errmsg(copy.handle()));
    }
    const int result = sqlite3_backup_step(backup, -1);
    copy.check(sqlite3_backup_finish(backup));
    if (result != SQLITE_DONE)
    {
        throw std::runtime_error("未能完整备份图库。");
    }
    verify(copy);
}

void Database::initialize()
{
    const bool fresh = needsSchema(*this, true);
    script("PRAGMA journal_mode=WAL;");
    Transaction transaction(*this);
    if (fresh)
    {
        script(schema);
        script(("PRAGMA application_id=" + QByteArray::number(applicationId)).constData());
        script(("PRAGMA user_version=" + QByteArray::number(schemaVersion)).constData());
        Query(*this, "INSERT INTO library VALUES(?,1)", QUuid::createUuid().toString(QUuid::WithoutBraces)).next();
    }
    if (fresh || !scalar(*this, "SELECT clean_exit FROM library WHERE length(uuid)=36"))
    {
        verify(*this);
    }
    // 旧重评均为固定时间，基准为零时直接沿用原到期时间。
    if (!fresh && !Query(*this, "SELECT 1 FROM pragma_table_info('reevaluation') WHERE name='nominal'").next())
    {
        script("ALTER TABLE reevaluation ADD COLUMN nominal INTEGER NOT NULL DEFAULT 0");
    }
    // 在已有账号关系旁保存分页核对标记，旧图库可直接补建，无需重写收藏或作品表。
    script(R"(
        CREATE TABLE IF NOT EXISTS bookmark_item(
            uid TEXT NOT NULL, work_id INTEGER NOT NULL, visibility TEXT NOT NULL, cycle TEXT NOT NULL,
            PRIMARY KEY(uid,work_id), FOREIGN KEY(uid,work_id) REFERENCES account_work ON DELETE CASCADE);
        CREATE TABLE IF NOT EXISTS artist_bookmark(
            plan INTEGER NOT NULL REFERENCES task_plan, pid TEXT NOT NULL, uid TEXT NOT NULL REFERENCES account,
            run INTEGER NOT NULL, state TEXT NOT NULL DEFAULT 'waiting', attempts INTEGER NOT NULL DEFAULT 0,
            wake INTEGER NOT NULL DEFAULT 0, message TEXT NOT NULL DEFAULT '',
            PRIMARY KEY(plan,pid), FOREIGN KEY(run,pid) REFERENCES discovery);
        -- 按入队顺序取下一页，避免每填补一个空位就按 id 重排整批待下载页。
        CREATE INDEX IF NOT EXISTS queued_page ON task_page(run,id) WHERE state='queued';
        CREATE INDEX IF NOT EXISTS pending_artist_bookmark ON artist_bookmark(wake,run) WHERE state='waiting';
    )");
    trackGallery(*this);
    script("UPDATE scan_run SET state='paused' WHERE state='scanning'; UPDATE library SET clean_exit=0;"
           "UPDATE inspection SET state='paused' WHERE state='running';"
           "UPDATE relocation SET state='paused' WHERE state='running';");
    transaction.commit();
}

void Database::enableStatementCache()
{
    // 只为长批次连接预留少量槽位，涵盖扫描、识别、写入用到的固定语句。
    idle_.reserve(32);
}

Database::Statement Database::prepare(const char *sql)
{
    for (auto &item : idle_)
    {
        if (std::strcmp(sqlite3_sql(item.get()), sql) == 0)
        {
            auto statement = std::move(item);
            item = std::move(idle_.back());
            idle_.pop_back();
            return statement;
        }
    }
    sqlite3_stmt *statement = nullptr;
    check(sqlite3_prepare_v2(handle(), sql, -1, &statement, nullptr));
    return Statement(statement, sqlite3_finalize);
}

Query::~Query()
{
    // 只有已释放读锁、清空参数的语句才可复用。嵌套查询始终有独立游标。
    if (db_.idle_.size() < db_.idle_.capacity() && sqlite3_reset(stmt_.get()) == SQLITE_OK
        && sqlite3_clear_bindings(stmt_.get()) == SQLITE_OK)
    {
        db_.idle_.push_back(std::move(stmt_));
    }
}

void Query::bind(qint64 value)
{
    db_.check(sqlite3_bind_int64(stmt_.get(), ++bound_, value));
}

void Query::bind(const QString &value)
{
    const auto bytes = value.toUtf8();
    db_.check(sqlite3_bind_text(stmt_.get(), ++bound_, bytes.constData(), int(bytes.size()), SQLITE_TRANSIENT));
}

bool Query::next()
{
    const int result = sqlite3_step(stmt_.get());
    if (result == SQLITE_ROW)
    {
        return true;
    }
    if (result != SQLITE_DONE)
    {
        db_.check(result);
    }
    return false;
}

qint64 Query::number(int column) const
{
    return sqlite3_column_int64(stmt_.get(), column);
}

QString Query::text(int column) const
{
    return QString::fromUtf8(reinterpret_cast<const char *>(sqlite3_column_text(stmt_.get(), column)));
}

QJsonDocument Query::json(int column) const
{
    // SQLite 的 UTF-8 缓冲区只在当前行有效。就地解析，避免经 QString 来回转码。
    const auto data = reinterpret_cast<const char *>(sqlite3_column_text(stmt_.get(), column));
    if (!data)
    {
        return QJsonDocument();
    }
    return QJsonDocument::fromJson(QByteArray::fromRawData(data, sqlite3_column_bytes(stmt_.get(), column)));
}

Transaction::Transaction(Database &db) : db_(db)
{
    db_.script("BEGIN IMMEDIATE");
}

Transaction::~Transaction()
{
    if (active_)
    {
        sqlite3_exec(db_.handle(), "ROLLBACK", nullptr, nullptr, nullptr);
    }
}

void Transaction::commit()
{
    db_.script("COMMIT");
    active_ = false;
}
