#include "database/Database.h"
#include "accounts/Profiles.h"
#include "library/Recognition.h"
#include "library/BatchDownloader.h"
#include <QJsonDocument>
#include <QJsonArray>
#include "library/Library.h"
#include "library/Statistics.h"
#include "library/Copies.h"
#include "library/Scan.h"
#include "archive/Inspection.h"
#include "archive/Backup.h"
#include "archive/Relocate.h"
#include "library/Search.h"
#include "library/Similarity.h"
#include "image/Tile.h"

#include <QImageReader>
#include <QPainter>
#include <QTemporaryDir>
#include <QTest>
#include <thread>

class LibraryTest : public QObject
{
    Q_OBJECT

private slots:
    void migrate()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("library.db"));
        const auto from = dir.filePath("from");
        Root target;
        target.path = dir.filePath("to");
        QVERIFY(QDir().mkpath(from) && QDir().mkpath(target.path));
        target.identity = directoryIdentity(target.path);
        QImage image(32, 32, QImage::Format_RGB32);
        image.fill(Qt::green);
        const auto path = from + "/88_p0.png";
        QVERIFY(image.save(path));
        ScanControl control;
        const auto db = library.databasePath();
        scanRoot(db, library.addRoot(from), true, control);
        const auto root = library.roots().first();
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, transferRoot(db, root, target, RootAction::Move, control, 1));
        control.pause = true;
        transferRoot(db, root, target, RootAction::Move, control);
        control.pause = false;
        transferRoot(db, root, target, RootAction::Backup, control);
        QVERIFY(QFileInfo::exists(path));
        const auto offline = dir.filePath("offline");
        QVERIFY(QDir().rename(from, offline));
        QVERIFY(!library.roots().first().online);
        transferRoot(db, root, target, RootAction::Remap, control);
        QVERIFY(library.gallery().cards.first().cover.available());
        QVERIFY(QDir().rename(offline, from));
        transferRoot(db, library.roots().first(), root, RootAction::Remap, control);
        transferRoot(db, root, target, RootAction::Move, control);
        QVERIFY(!QFileInfo::exists(path));
        QVERIFY(library.gallery().cards.first().cover.available());
    }

    void recovery()
    {
        QTemporaryDir dir;
        Library source(dir.filePath("library.db"));
        auto &db = source.database();
        assignWork(db, "221", 0);
        QString path;
        for (int i = 0; i < 15; ++i)
        {
            path = dailyBackup(source, QDate(2025, 1, 1).addMonths(i));
        }
        QCOMPARE(QDir(backupFolder(source)).entryList(QDir::Files).size(), 12);
        const auto dest = dir.filePath("restore.db");
        QCOMPARE(restoreSnapshot(path, dest), validateLibrary(db));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, restoreSnapshot(path, dest));
        Library restored(dest);
        QVERIFY(Query(restored.database(), "SELECT 1 FROM work WHERE external_id='221'").next());
        QVERIFY(!Query(db, "SELECT 1 FROM download_setting WHERE key='pauseAll'").next());
    }

    void similarity()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("test.db");
        QDir images(dir.filePath("images"));
        QVERIFY(images.mkpath("."));
        QImage image(480, 320, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        painter.setBrush(Qt::darkBlue);
        painter.drawEllipse(50, 80, 165, 180);
        painter.fillRect(280, 40, 127, 224, Qt::red);
        painter.end();
        QVERIFY(image.save(images.filePath("11_p0.png")));
        QVERIFY(image.scaled(240, 160).save(images.filePath("12_p0.png")));
        QVERIFY(image.save(images.filePath("13_p0.jpg"), "jpg", 70));
        QVERIFY(image.transformed(QTransform::fromScale(-1, 1)).save(images.filePath("14_p0.png")));
        {
            Library library(path);
            ScanControl scan;
            scanRoot(path, library.addRoot(images.path()), false, scan);
            ScanControl index;
            const auto result = findSimilar(path, index);
            QCOMPARE(index.processed.load(), 4);
            QCOMPARE(result.pairs.size(), 3);
            for (const auto &pair : result.pairs)
            {
                QVERIFY(pair.distance <= Perceptual::threshold);
                rememberPair(library.database(), pair, "忽略此组");
            }
        }
        Library reopened(path);
        ScanControl cached;
        QVERIFY(findSimilar(path, cached).pairs.isEmpty());
        QCOMPARE(cached.skipped.load(), 4);
        image.setPixelColor(50, 50, Qt::black);
        QVERIFY(image.save(images.filePath("11_p0.png")));
        scanRoot(path, reopened.roots().first().id, true, cached);
        ScanControl updated;
        QCOMPARE(findSimilar(path, updated).pairs.size(), 2);
        QCOMPARE(updated.processed.load(), 1);
    }

    void sharedCopies()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("test.db"));
        auto &db = library.database();
        QImage image(24, 20, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(QDir(dir.path()).mkdir("images"));
        QVERIFY(image.save(dir.filePath("images/11_p0.png")));
        QVERIFY(QFile::copy(dir.filePath("images/11_p0.png"), dir.filePath("images/22_p0.png")));
        ScanControl scan;
        const auto root = library.addRoot(dir.filePath("images"));
        scanRoot(library.databasePath(), root, false, scan);
        const auto content = duplicateContents(db).first();
        auto group = copies(db, content);
        QCOMPARE(group.size(), 2);
        const auto original = group.first().file;
        QVERIFY(original.stamp != group.last().file.stamp);
        QCOMPARE(library.gallery().bytes, original.bytes * 2);
        auto stats = statistics(library);
        QCOMPARE(stats.works, 2);
        QCOMPARE(stats.pages, 2);
        QCOMPARE(stats.redundant, original.bytes);
        QCOMPARE(stats.ratios.value("6 : 5"), 2);
        QCOMPARE(stats.formats.value("PNG"), 2);
        QCOMPARE(stats.days.first(), 2);
        const auto stale = planCopy(group, CopyAction::Unify, 1, 0, 0);
        applyCopy(db, planCopy(group, CopyAction::Link, 1, 0, 0));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, applyCopy(db, stale));
        group = copies(db, content);
        QCOMPARE(group.first().file.stamp, group.last().file.stamp);
        QCOMPARE(library.gallery().bytes, original.bytes);
        stats = statistics(library);
        QCOMPARE(stats.bytes, original.bytes);
        QCOMPARE(stats.volumes.first(), original.bytes);
        QCOMPARE(stats.redundant, 0);
        applyCopy(db, planCopy(group, CopyAction::Unify, 1, 0, 0));
        scanRoot(library.databasePath(), root, true, scan);
        const auto cards = library.gallery().cards;
        QCOMPARE(cards.size(), 2);
        QCOMPARE(cards.last().cover.id, cards.first().cover.id);
        QCOMPARE(library.gallery().files, 1);
        recordVisit(db, cards.first().id);
        stats = statistics(library);
        QCOMPARE(stats.files, 1);
        QCOMPARE(stats.viewed.first().first, cards.first().id);
        group = copies(db, content);
        QCOMPARE(group.first().activeCount(), 2);
        const auto shared = planCopy(group, CopyAction::Ignore, 0, 0);
        QVERIFY(!shared.physical);
        applyCopy(db, shared);
        QCOMPARE(library.gallery().cards.size(), 1);
        QVERIFY(library.gallery().cards.first().cover.available());
        QVERIFY(!exclusionReason(db, shared.ref().pid, "", 0).isEmpty());
        QVERIFY(QFile::remove(group.last().file.path()));
        const auto last = planCopy(copies(db, content), CopyAction::Trash, 0, 0);
        QVERIFY(last.last);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, applyCopy(db, last));
        const auto unavailable = [](const Location &)
        {
            return false;
        };
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, applyCopy(db, last, true, unavailable));
        QVERIFY(verified(original));
        applyCopy(db, planCopy(copies(db, content), CopyAction::Remove, 0, 0));
        scanRoot(library.databasePath(), root, true, scan);
        QVERIFY(library.gallery().cards.isEmpty());
        applyCopy(db, planCopy(copies(db, content), CopyAction::Restore, 0, 0));
        QCOMPARE(library.gallery().cards.size(), 1);
        const auto block = planCopy(copies(db, content), CopyAction::BlockWork, 0, 0);
        applyCopy(db, block);
        QCOMPARE(exclusionReason(db, block.ref().pid, "", 1), "作品黑名单");
        QVERIFY(verified(original));
        const auto changed = planCopy(copies(db, content), CopyAction::Trash, 0, 0);
        image.fill(Qt::blue);
        QVERIFY(image.save(original.path()));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, applyCopy(db, changed, true, unavailable));
        QVERIFY(QFile::exists(original.path()));
    }

    void accounts()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("图库.db");
        {
            Library library(path);
            auto &accounts = library.accounts();
            auto first = accounts.verify(accounts.begin(), "11", "甲");
            auto second = accounts.verify(accounts.begin(), "22", "乙");
            QVERIFY(first.profile != second.profile);
            Profiles profiles(dir.filePath("用户甲"));
            QVERIFY(profiles.folder("../越界").isEmpty());
            QVERIFY(QDir().mkpath(profiles.folder(first.profile)));
            QVERIFY(profiles.remember(first) && profiles.remembered(first));
            QVERIFY(!Profiles(dir.filePath("用户乙")).remembered(first));
            auto mismatch = second;
            mismatch.profile = first.profile;
            QVERIFY(!profiles.remembered(mismatch));
            OAuthGrant grant;
            grant.clientId = "collector-test";
            grant.refreshToken = "local-test-value";
            QVERIFY(profiles.remember(first, grant));
            QVERIFY(!profiles.remembered(first) && !profiles.grant(mismatch).valid());
            QCOMPARE(profiles.grant(first).refreshToken, grant.refreshToken);
            QFile binding(profiles.folder(first.profile) + ".binding");
            QVERIFY(binding.open(QIODevice::ReadOnly));
            QVERIFY(!binding.readAll().contains(grant.refreshToken.toUtf8()));
            binding.close();
            QVERIFY(profiles.forget(first.profile) && !profiles.remembered(first));
            QVERIFY(!profiles.grant(first).valid());
            accounts.select("22");
            auto a = accounts.session("11");
            auto b = accounts.session("22");
            QVERIFY(accounts.active(a) && accounts.active(b));
            QImage image(30, 30, QImage::Format_RGB32);
            image.fill(Qt::red);
            QVERIFY(QDir(dir.path()).mkdir("作品") && image.save(dir.filePath("作品/123_p0.png")));
            ScanControl scan;
            scanRoot(path, library.addRoot(dir.filePath("作品")), false, scan);
            const auto work = library.gallery().cards.first().id;
            Observation source;
            source.entry = "搜索";
            source.artist = "777";
            source.bookmarked = true;
            source.following = false;
            accounts.observe(a, work, source);
            source.bookmarked = false;
            source.following = true;
            accounts.observe(b, work, source);
            accounts.observe(b, work, source);
            Marks marks;
            marks.rating = 5;
            library.setMarks(work, marks);
            accounts.expire(a);
            QVERIFY(!accounts.active(a) && accounts.active(b));
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, accounts.verify(accounts.begin("11"), "22", "乙"));
            auto late = accounts.begin("11");
            accounts.signOut("11");
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, accounts.verify(late, "11", "甲"));
            const auto restored = accounts.verify(accounts.begin("11"), "11", QString());
            QCOMPARE(restored.profile, first.profile);
            QCOMPARE(restored.name, first.name);
            accounts.expire(a);
            QVERIFY(accounts.active(accounts.session("11")) && !accounts.active(accounts.session("11", true)));
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, accounts.observe(a, 1, Observation()));
        }
        Library reopened(path);
        auto &accounts = reopened.accounts();
        QCOMPARE(accounts.list().size(), 2);
        QVERIFY(accounts.list().last().selected);
        QVERIFY(!accounts.active(accounts.session("22")));
        const auto gallery = reopened.gallery();
        QCOMPARE(gallery.files, 1);
        QCOMPARE(gallery.cards.size(), 1);
        const auto &card = gallery.cards.first();
        QCOMPARE(card.origins.size(), 2);
        QVERIFY(Search("account:11 account:22 rating:5").matches(card) && !Search("account:1").matches(card));
        QVERIFY(card.origins.first().bookmarked == true && card.origins.first().following == false);
        QVERIFY(card.origins.last().bookmarked == false && card.origins.last().following == true);
        GalleryIndex index(reopened);
        QCOMPARE(index.select("heart", "bookmark:11 OR bookmark:22", 0).cards.size(), 1);
        QVERIFY(index.select("heart", "bookmark:11 AND bookmark:22", 0).cards.isEmpty());
        QVERIFY(index.select("all", "favorite:true", 0).cards.isEmpty());
        const auto cached = index.catalog().cards;
        Database worker(path);
        reopened.database().script("INSERT INTO download_setting VALUES('probe','')");
        worker.script("DELETE FROM download_setting WHERE key='probe'");
        QVERIFY(index.catalog().cards.constData() == cached.constData());
        worker.script("UPDATE account_work SET bookmarked=1 WHERE uid='22'");
        QCOMPARE(index.select("heart", "bookmark:11 AND bookmark:22", 0).cards.size(), 1);
        auto marks = card.marks;
        marks.hidden = true;
        reopened.setMarks(card.id, marks);
        QVERIFY(index.select("all", "", 0).cards.isEmpty());
        QCOMPARE(index.select("hidden", "", 0).cards.size(), 1);
    }

    void fileChanges()
    {
        QTemporaryDir dir;
        QDir tree(dir.path());
        QVERIFY(tree.mkdir("原") && tree.mkdir("目标"));
        QImage image(32, 32, QImage::Format_RGB32);
        image.fill(Qt::green);
        QVERIFY(image.save(tree.filePath("原/123_p0.png")));
        Library library(tree.filePath("index.db"));
        ScanControl scan;
        const auto id = library.addRoot(tree.filePath("原"));
        library.addRoot(tree.filePath("目标"));
        scanRoot(library.databasePath(), id, false, scan);
        const auto plan = [&](Operation operation, const QString &arg)
        {
            return library.plan(library.gallery().cards, operation, arg).first();
        };
        auto rename = plan(Operation::Rename, "花园");
        QVERIFY(rename.issue.isEmpty());
        auto undo = library.apply(rename);
        QVERIFY(QFileInfo::exists(tree.filePath("原/花园.png")));
        QVERIFY(image.save(tree.filePath("原/123_p0.png")));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, library.apply(undo));
        QVERIFY(QFileInfo::exists(tree.filePath("原/花园.png")));
        auto reverse = library.apply(plan(Operation::Move, tree.filePath("目标")));
        QVERIFY(QFileInfo::exists(tree.filePath("目标/花园.png")));
        library.apply(reverse);
        QVERIFY(QFileInfo::exists(tree.filePath("原/花园.png")));
        QTemporaryDir other(QDir::current().filePath("move-XXXXXX"));
        library.addRoot(other.path());
        const auto back = library.apply(plan(Operation::Move, other.path()));
        QVERIFY(!QFileInfo::exists(tree.filePath("原/花园.png")));
        QVERIFY(back.source.available());
        library.apply(back);
        QVERIFY(!QFileInfo::exists(other.filePath("花园.png")));
        library.apply(plan(Operation::Export, tree.filePath("目标")));
        QFile record(tree.filePath("目标/花园.png.json"));
        QVERIFY(record.open(QIODevice::ReadOnly));
        const auto data = QJsonDocument::fromJson(record.readAll()).object();
        QCOMPARE(data.value("id").toString(), "123_p0");
        QCOMPARE(data.value("ext").toString(), "png");
        QVERIFY(data.contains("personal") && data.contains("sha256"));
        library.apply(plan(Operation::Copy, tree.filePath("目标")));
        QCOMPARE(library.gallery().files, 2);
        QVERIFY(!plan(Operation::Copy, tree.filePath("目标")).issue.isEmpty());
        QVERIFY(!plan(Operation::Rename, "../越界").issue.isEmpty());
    }

    void search()
    {
        Card item;
        item.tags << "猫耳";
        item.artist = "初音 未来";
        item.pid = "123";
        item.marks.rating = 4;
        item.source.insert("publishedAt", "2026-03-31");
        item.source.insert("pageCount", 8);
        item.source.insert("type", "manga");
        item.source.insert("ai", false);
        item.source.insert("likes", 88);
        item.source.insert("views", 1200);
        QVERIFY(Search("likes:>=80 views:>1000").matches(item));
        item.cover.size = QSize(2000, 3000);
        QVERIFY(Search("猫 初音").matches(item));
        QVERIFY(!Search("tag:猫").matches(item));
        QVERIFY(Search(item.link()).matches(item));
        const Search query(R"((artist:"初音 未来" OR tag:猫) -tag:海 rating:>=4 type:manga pages:8
            status:incomplete date:2025..2026 ai:false width:>1920)");
        QVERIFY(query.matches(item));
        QVERIFY(Search(Search::expression(query.rules())).matches(item));
        item.source.remove("ai");
        QVERIFY(!query.matches(item));
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, Search("坏字段:猫"));
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, Search("a OR (tag:猫"));
    }

    void import()
    {
        QTemporaryDir dir;
        QDir root(dir.filePath("作品"));
        QVERIFY(root.mkpath("."));
        QImage image(100, 120, QImage::Format_RGB32);
        const QStringList names = QStringList() << "111_p0.png" << "111_p1.jpg" << "插画.webp"
            << "x222-5.png" << "[333] 测试.png" << "444_p0.png" << "无编号.png" << "内嵌.png";
        int i = 0;
        for (const auto &name : names)
        {
            image.fill(QColor(10, ++i * 25, 180));
            if (name == "内嵌.png")
            {
                image.setText("Source", "https://i.pximg.net/img-original/img/2024/01/01/777_p3.png");
            }
            QVERIFY(image.save(root.filePath(name)));
        }
        QVERIFY(QFile::copy(root.filePath("111_p0.png"), root.filePath("副本.png")));
        QFile json(root.filePath("信息.json"));
        QVERIFY(json.open(QFile::WriteOnly));
        json.write(R"({"schemaVersion":1,"site":"pixiv","id":"555","tags":["猫"],"pageCount":5,"pages":[{"index":3,"versions":[
            {"relativePath":"插画.webp"},{"relativePath":"444_p0.png"},{"relativePath":"../无编号.png"}]}]})");
        json.close();
        Library library(dir.filePath("图库.db"));
        const auto id = library.addRoot(root.path(), "x{pid}-{page}.{ext}");
        ScanControl first;
        const auto db = library.databasePath();
        const auto result = scanRoot(db, id, false, first);
        QVERIFY2(result.state == "ready", qPrintable(result.message));
        const auto gallery = library.gallery();
        QCOMPARE(gallery.files, 9);
        QCOMPARE(gallery.cards.size(), 7);
        QCOMPARE(library.gallery(true).cards.size(), 3);
        GalleryIndex index(library);
        QCOMPARE(index.select("pending", "", 0).cards.size(), 3);
        QCOMPARE(index.select("all", "pid:１１１", 0).cards.first().pages, 2);
        QCOMPARE(index.select("all", "pid:999", 0).cards.size(), 0);
        QMap<QString, int> pages;
        qint64 conflict = 0;
        for (const auto &card : gallery.cards)
        {
            const auto files = library.locations(card.id);
            if (card.pid == "111")
            {
                QCOMPARE(card.pages, 2);
                QCOMPARE(files.size(), 3);
            }
            for (const auto &file : files)
            {
                QVERIFY(file.available());
                const auto part = decodeTile(file, QRect(9, 15, 70, 66), QSize(35, 33));
                QVERIFY2(part.size() == QSize(35, 33), qPrintable(file.path()));
                pages.insert(file.relative, file.page);
                if (file.relative == "444_p0.png")
                {
                    QVERIFY(file.evidence.contains("冲突"));
                    conflict = file.id;
                }
                if (file.relative == "内嵌.png")
                {
                    QCOMPARE(card.pid, "777");
                    QCOMPARE(file.page, 3);
                }
            }
        }
        QCOMPARE(pages.value("无编号.png"), -1);
        QCOMPARE(pages.value("插画.webp"), 3);
        QCOMPARE(pages.value("x222-5.png"), 5);
        QVERIFY(conflict);
        Marks marks;
        marks.rating = 4;
        marks.categories << "插画/风景" << "喜欢";
        marks.tags << "夜";
        for (const auto &item : gallery.cards)
        {
            if (item.cover.id == conflict)
            {
                library.setMarks(item.id, marks);
                QVERIFY_THROWS_EXCEPTION(std::runtime_error, library.setMarks(item.id, marks));
            }
        }
        const auto target = library.confirm(conflict, "111", 2);
        TagEntry tag;
        tag.translation = "ねこ";
        tag.aliases << "猫咪";
        library.defineTag("猫", tag);
        tag.aliases = QStringList() << "猫咪";
        library.defineTag("小猫", tag);
        QCOMPARE(index.select("all", "ねこ", 0).cards.first().pid, "555");
        QCOMPARE(index.select("all", "tag:小猫 tag:ねこ", 0).cards.first().pid, "555");
        QCOMPARE(index.select("all", "tag:不存在 OR (pid:５５５ -tag:不存在)", 0).cards.size(), 1);
        QVERIFY(index.select("all", "pid:555 tag:ね", 0).cards.isEmpty());
        QCOMPARE(index.select("all", "夜", 0).cards.first().id, target);
        const auto updated = library.gallery();
        for (const auto &item : updated.cards)
        {
            if (item.id == target)
            {
                QCOMPARE(item.marks.tags, marks.tags);
                QCOMPARE(item.marks.categories, marks.categories);
            }
            if (item.pid == "555")
            {
                QCOMPARE(item.total(), 5);
                QVERIFY(Search("tag:小猫 tag:ねこ").matches(item));
                QVERIFY(item.incomplete() && item.translations.contains("ねこ") && item.aliases.contains("猫咪"));
            }
        }
        ScanControl second;
        QCOMPARE(scanRoot(db, id, false, second).state, "ready");
        QCOMPARE(second.skipped.load(), 7);
        QCOMPARE(library.gallery().cards.size(), 6);
        ScanControl full;
        QCOMPARE(scanRoot(db, id, true, full).state, "ready");
        QCOMPARE(full.processed.load(), 9);
        QCOMPARE(library.gallery().cards.size(), 6);
        Database check(db);
        QVERIFY(!Query(check, "SELECT 1 FROM work WHERE NOT EXISTS(SELECT 1 FROM file_location WHERE work_id=work.id)").next());
        QVERIFY(json.open(QFile::WriteOnly));
        json.write(R"({"schemaVersion":1,"site":"pixiv","id":"555","pages":[{"index":4,"versions":[
            {"relativePath":"插画.webp"}]}]})");
        json.close();
        ScanControl changed;
        QCOMPARE(scanRoot(db, id, false, changed).state, "ready");
        QCOMPARE(changed.skipped.load(), 5); // 两个待识别文件，另两条 JSON 引用有变化。
        QVERIFY(Query(check, "SELECT 1 FROM file_location WHERE path='插画.webp' AND page_no=4").next());
        for (const auto &item : library.gallery().cards)
        {
            if (item.pid == "555")
            {
                QVERIFY(item.tags.isEmpty() && item.pastTags.contains("猫"));
                QVERIFY(Search("猫").matches(item) && !Search("tag:猫").matches(item));
            }
        }
    }

    void resume()
    {
        QTemporaryDir dir;
        const auto db = dir.filePath("library.db");
        QDir tree(dir.path());
        QVERIFY(tree.mkdir("原图"));
        QImage image(50, 50, QImage::Format_RGB32);
        for (int n = 0; n < 80; ++n)
        {
            image.fill(QColor(n, 20, 30));
            QVERIFY(image.save(dir.filePath(QString("原图/123_p%1.png").arg(n))));
        }
        qint64 id;
        {
            Library library(db);
            id = library.addRoot(tree.filePath("原图"));
            ScanControl scan;
            std::jthread pause([&](std::stop_token stop)
            {
                while (scan.processed < 5 && !stop.stop_requested())
                {
                    std::this_thread::yield();
                }
                scan.pause = true;
            });
            QCOMPARE(scanRoot(db, id, false, scan).state, "paused");
            QVERIFY(library.gallery().files < 80);
        }
        Library library(db);
        QCOMPARE(library.roots().first().state, "paused");
        ScanControl resume;
        QCOMPARE(scanRoot(db, id, false, resume).state, "ready");
        QVERIFY(resume.skipped >= 5);
        GalleryIndex index(library);
        QCOMPARE(index.select("all", "", 0).cards.first().pages, 80);
        ScanControl unchanged;
        QCOMPARE(scanRoot(db, id, false, unchanged).state, "ready");
        QCOMPARE(unchanged.skipped.load(), 80);
        QVERIFY(!Query(library.database(), "SELECT 1 FROM gallery_dirty UNION ALL SELECT 1 FROM changed_root").next());
        QVERIFY(tree.rename("原图", "暂离"));
        ScanControl offline;
        QCOMPARE(scanRoot(db, id, false, offline).state, "offline");
        QCOMPARE(index.select("all", "", 0).cards.first().cover.status, "offline");
        QVERIFY(tree.rename("暂离", "原图"));
        QVERIFY(tree.rename("原图/123_p1.png", "暂存.png"));
        ScanControl delta;
        QCOMPARE(scanRoot(db, id, false, delta).state, "ready");
        QCOMPARE(delta.skipped.load(), 79);
        QCOMPARE(index.select("all", "", 0).cards.first().present, 79);
        QCOMPARE(library.locations(library.gallery().cards.first().id)[1].status, "missing");
        QVERIFY(tree.rename("原图", "暂离"));
        QVERIFY(tree.mkdir("原图"));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, library.relocate(id, tree.filePath("原图")));
        QCOMPARE(library.gallery().files, 80);
    }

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

    void downloaderMetadata()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkdir("作品"));
        QDir root(dir.filePath("作品"));
        QImage image(8, 6, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(root.filePath("123_p001-花.png")));
        QFile json(root.filePath("123-花-meta.json"));
        QVERIFY(json.open(QIODevice::WriteOnly));
        json.write(R"({"idNum":123,"id":"123_p0","index":0,"type":1,"pageCount":3,"user":"画师","userId":"98",
            "original":"https:\/\/i.pximg.net/img-original/img/123_p0.png","ext":"png",
            "thumb":"https:\/\/i.pximg.net/c/250x250_80_a2/custom-thumb/img/123_p0_custom1200.jpg",
            "title":"花","tags":["花束"],"tagsTranslOnly":["bouquet"],"bmk":12,"aiType":2,"bookmarkTags":["私有"]})");
        json.close();
        QFile text(root.filePath("123-花-简介.txt"));
        QVERIFY(text.open(QIODevice::WriteOnly));
        text.write("月下花束");
        text.close();
        Library library(dir.filePath("test.db"));
        ScanControl scan;
        const auto id = library.addRoot(root.path());
        QCOMPARE(scanRoot(library.databasePath(), id, false, scan).state, "ready");
        const auto card = library.gallery().cards.first();
        QCOMPARE(card.pid, "123");
        QCOMPARE(card.cover.page, 1);
        QCOMPARE(card.total(), 3);
        QCOMPARE(card.artist, "画师");
        QCOMPARE(card.source.value("description").toString(), "月下花束");
        QCOMPARE(card.source.value("artistId").toString(), "98");
        QCOMPARE(card.source.value("bookmarks").toInt(), 12);
        QVERIFY(card.tags.contains("花束") && card.translations.contains("bouquet"));
        QVERIFY(!card.source.contains("bookmarkTags"));
        QFile output(dir.filePath("result.json"));
        BatchDownloader::exportResults(library.gallery().cards, output.fileName());
        QVERIFY(output.open(QIODevice::ReadOnly));
        const auto rows = QJsonDocument::fromJson(output.readAll()).array();
        QCOMPARE(rows.size(), 3);
        QCOMPARE(rows.last().toObject().value("id").toString(), "123_p2");
        QCOMPARE(rows.last().toObject().value("original").toString(), "https://i.pximg.net/img-original/img/123_p2.png");
        QCOMPARE(rows.last().toObject().value("thumb").toString(),
            "https://i.pximg.net/c/250x250_80_a2/img-master/img/123_p2_square1200.jpg");
        QVERIFY(!rows.first().toObject().contains("personal"));
        output.close();
        QVERIFY(json.remove());
        QVERIFY(output.copy(root.filePath("result.json")));
        QCOMPARE(scanRoot(library.databasePath(), id, true, scan).state, "ready");
        QCOMPARE(library.gallery().cards.first().artist, "画师");
        QVERIFY(!Query(library.database(), "SELECT 1 FROM original").next());
    }

    void sidecarDescriptions()
    {
        QTemporaryDir dir;
        QDir root(dir.filePath("作品"));
        QVERIFY(root.mkpath("."));
        const QString stem = "画师_pid123_花p0";
        QImage image(8, 6, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(root.filePath(stem + ".png")));
        image.fill(Qt::green);
        QVERIFY(image.save(root.filePath("画师_pid123_花p1.png")));
        image.fill(Qt::blue);
        QVERIFY(image.save(root.filePath("风景.png")));
        const auto write = [&](const QString &name, const QByteArray &bytes)
        {
            QFile file(root.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(bytes), bytes.size());
        };
        write(stem + "-meta.json", R"({"idNum":123,"id":"123_p0","type":1,"pageCount":2,
            "title":"花","user":"画师","tags":["植物"],"description":"原简介"})");
        write(stem + "-简介-links.txt", "\xef\xbb\xbf花园\r\nhttps://example.org");
        write("风景.txt", "山川");
        Library library(dir.filePath("test.db"));
        const auto id = library.addRoot(root.path());
        const auto scan = [&]()
        {
            ScanControl control;
            QCOMPARE(scanRoot(library.databasePath(), id, false, control).state, "ready");
        };
        scan();
        GalleryIndex index(library);
        const auto cards = index.select("all", "pid:123 tag:植物 description:花园", 0).cards;
        QCOMPARE(cards.size(), 1);
        QCOMPARE(cards.first().pages, 2);
        QCOMPARE(cards.first().source.value("description").toString(), "花园\nhttps://example.org");
        QCOMPARE(index.select("pending", "山川", 0).cards.size(), 1);
        QVERIFY(root.remove(stem + "-简介-links.txt"));
        write(stem + "-简介.txt", "新版简介");
        scan();
        QCOMPARE(index.select("all", "新版简介", 0).cards.size(), 1);
        QVERIFY(root.remove(stem + "-简介.txt"));
        QVERIFY(root.remove("风景.txt"));
        scan();
        QCOMPARE(index.select("all", "原简介", 0).cards.size(), 1);
        QVERIFY(index.select("all", "山川", 0).cards.isEmpty());
    }

    void recognition()
    {
        QVERIFY(QImageReader::supportedImageFormats().contains("jpeg"));
        QVERIFY(QImageReader::supportedImageFormats().contains("webp"));
        const QStringList names = QStringList() << "123_p4.png" << "标题_pid123_画师_p4.jpg" << "画师 - 123_p4.png"
            << "画师_pid123_标题p2.夏p004.png";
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

    void inspection()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("test.db");
        Library library(path);
        QDir(dir.path()).mkdir("images");
        const auto id = library.addRoot(dir.filePath("images"));
        QImage image(8, 8, QImage::Format_RGB32);
        image.fill(Qt::red);
        const auto file = dir.filePath("images/42_p0.png");
        QVERIFY(image.save(file));
        ScanControl control;
        QCOMPARE(scanRoot(path, id, true, control).state, "ready");
        Inspection options;
        options.deep = true;
        control.pause = true;
        options.resume = inspectLibrary(path, options, control);
        control.pause = false;
        QVERIFY(image.save(dir.filePath("images/43_p0.png")));
        QVERIFY(QFile::remove(file));
        auto &db = library.database();
        QCOMPARE(findings(db, inspectLibrary(path, options, control)).size(), 2);
        options.resume = 0;
        options.manual = false;
        QCOMPARE(findings(db, inspectLibrary(path, options, control)).size(), 1);
    }

    void databaseFormat()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("图库.db");
        {
            Library library(path);
            auto &db = library.database();
            db.script("CREATE VIRTUAL TABLE temp.search USING fts5(title)");
            QVERIFY(Query(db, "SELECT 1 FROM pragma_application_id WHERE application_id=0x50435631").next());
            QVERIFY(Query(db, "SELECT 1 FROM pragma_user_version WHERE user_version=1").next());
        }
        Library reopened(path);
        const auto target = dir.filePath("恢复.db");
        const auto reject = [&](const QString &name, const QByteArray &header)
        {
            const auto file = dir.filePath(name);
            {
                Database sample(file, true);
                sample.script("CREATE TABLE marker(id INTEGER)");
                sample.script(header.constData());
            }
            QVERIFY_THROWS_EXCEPTION(Database::FormatError, Library(file, nullptr));
            QVERIFY_THROWS_EXCEPTION(Database::FormatError, Database(file, false));
            QVERIFY_THROWS_EXCEPTION(Database::FormatError, restoreSnapshot(file, target));
        };
        reject("其他应用.db", "PRAGMA application_id=42; PRAGMA user_version=1");
        reject("未知版本.db", "PRAGMA application_id=0x50435631; PRAGMA user_version=2");
        reject("无标识.db", "");
        QVERIFY(!QFileInfo::exists(target));
        QVERIFY(!QDir(dir.filePath("backups")).exists());
    }
};

QTEST_GUILESS_MAIN(LibraryTest)
#include "library_test.moc"
