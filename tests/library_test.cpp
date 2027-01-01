#include "database/Database.h"
#include "library/Recognition.h"
#include "library/Library.h"

#include <QImageReader>
#include <QTemporaryDir>
#include <QTest>

class LibraryTest : public QObject
{
    Q_OBJECT

private slots:
    void roots()
    {
        QTemporaryDir dir;
        QDir tree(dir.path());
        QVERIFY(tree.mkpath("照片/子目录") && tree.mkpath("漫画"));
        Library library(dir.filePath("data/index.db"));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Library(library.databasePath()));
        const auto id = library.addRoot(tree.filePath("照片"));
        library.setDefault(id);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, library.addRoot(tree.filePath("照片/子目录")));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, library.addRoot(tree.filePath("照片")));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, library.relocate(id, tree.filePath("漫画")));
        library.setDefault(library.addRoot(tree.filePath("漫画")));
        QVERIFY(tree.rename("照片", "新路径"));
        QVERIFY(!library.roots().first().online);
        library.relocate(id, tree.filePath("新路径"));
        const auto roots = library.roots();
        QVERIFY(roots.first().online && !roots.first().writable && roots.last().writable);
        QVERIFY(library.gallery().cards.isEmpty());
    }

    void recognition()
    {
        QVERIFY(QImageReader::supportedImageFormats().contains("jpeg"));
        QVERIFY(QImageReader::supportedImageFormats().contains("webp"));
        const QStringList names = QStringList() << "123_p4.png" << "标题_pid123_画师_p4.jpg" << "画师 - 123_p4.png";
        for (const auto &file : names)
        {
            Clues clues;
            readName(clues, file, QRegularExpression());
            QCOMPARE(clues.pid, "123");
            QCOMPARE(clues.page, 4);
        }
        Clues clues;
        readName(clues, "[123] 标题.png", QRegularExpression());
        QCOMPARE(clues.page, -1);
        QVERIFY(readName(clues, "图/456-2.png", compilePattern("{artist}/{pid}-{page}.{ext}")));
        QVERIFY(clues.conflict);
        QCOMPARE(clues.pid, "123");
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, compilePattern("{page}.png"));
    }

    void migration()
    {
        QTemporaryDir dir;
        Database db(dir.filePath("图库.db"), true);
        db.initialize();
        db.script("CREATE VIRTUAL TABLE temp.search USING fts5(title);"
                  "DROP TABLE scan_run; ALTER TABLE file_location DROP COLUMN seen;"
                  "ALTER TABLE file_location DROP COLUMN status; DELETE FROM migration WHERE version=2;"
                  "INSERT INTO library_root(id,path,identity,pattern) VALUES(1,'test','id','');"
                  "PRAGMA user_version=1;");
        // 升级冲突必须回滚已执行的 ALTER TABLE，旧版仍能打开。
        db.script("CREATE TABLE scan_run(dummy)");
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, db.initialize());
        QVERIFY(!Query(db, "SELECT 1 FROM pragma_table_info('file_location') WHERE name='seen'").next());
        db.script("DROP TABLE scan_run");
        db.initialize();
        QVERIFY(Query(db, "SELECT 1 FROM scan_run WHERE root_id=1 AND state='new'").next());
        const QDir backups(dir.filePath("backups"));
        QCOMPARE(backups.entryList(QDir::Files).size(), 2);
        Database copy(backups.filePath(backups.entryList(QDir::Files).first()));
        QVERIFY(Query(copy, "SELECT 1 FROM pragma_user_version WHERE user_version=1").next());
        db.script("PRAGMA user_version=99");
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, db.initialize());
        QVERIFY(Query(db, "SELECT 1 FROM pragma_user_version WHERE user_version=99").next());
    }
};

QTEST_GUILESS_MAIN(LibraryTest)
#include "library_test.moc"
