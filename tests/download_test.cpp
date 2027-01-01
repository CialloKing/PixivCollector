#include "download/Input.h"
#include "filter/Rules.h"

#include <QJsonArray>
#include <QtTest>

class DownloadTest : public QObject
{
    Q_OBJECT

private slots:
    void filtering()
    {
        QJsonObject rule;
        rule.insert("field", "width");
        rule.insert("op", "至少");
        rule.insert("value", "1920");
        QJsonObject preset;
        preset.insert("schemaVersion", 1);
        preset.insert("rule", rule);
        QJsonArray pages;
        for (int i = 0; i < 20; ++i)
        {
            QJsonObject page;
            page.insert("width", i > 0 && i <= 5 ? 1920 : 100);
            pages.append(page);
        }
        QList<int> counts;
        for (const auto &mode : Rules::modes())
        {
            preset.insert("mode", mode);
            const auto rows = Rules::evaluate(preset, QJsonObject(), pages);
            int selected = 0;
            for (const auto &row : rows)
            {
                selected += row.match;
            }
            counts << selected;
        }
        QList<int> expected;
        expected << 20 << 0 << 0 << 5;
        QCOMPARE(counts, expected);
        pages.append(QJsonObject());
        QCOMPARE(Rules::evaluate(preset, QJsonObject(), pages).last().match, -1);
        rule.insert("op", "正则");
        rule.insert("value", "[");
        preset.insert("rule", rule);
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, Rules::validate(preset));
    }

    void input()
    {
        const auto input = parseInput("pid,page\n12,1\n\"12\",0\n13\nhttps://www.pixiv.net/en/artworks/13\n"
                                      "https://other.test/artworks/99\n14,-1");
        QCOMPARE(input.pages.size(), 2);
        QCOMPARE(input.pages.value("12").toArray().size(), 2);
        QCOMPARE(input.messages.size(), 3);
        QCOMPARE(parseInput("https://www.pixiv.net/users/24", true).pages.keys().first(), "24");
        QJsonObject work, page;
        work.insert("id", "42");
        work.insert("artistName", "a/b");
        work.insert("artistId", "56");
        work.insert("pageCount", 2);
        page.insert("page", 0);
        page.insert("ext", "jpg");
        QCOMPARE(targetName(defaultPattern, work, page, ""), "a_b (UID56)/42_p0.jpg");
        const QStringList invalid =
        {
            "../{pid}_{page}.{ext}", "{pid}.{ext}", "NUL/{pid}_{page}.{ext}"
        };
        for (const auto &bad : invalid)
        {
            QVERIFY_THROWS_EXCEPTION(std::invalid_argument, targetName(bad, work, page, ""));
        }
    }
};

QTEST_GUILESS_MAIN(DownloadTest)
#include "download_test.moc"
