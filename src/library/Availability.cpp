#include "Availability.h"
#include "providers/Pixiv.h"

#include <QDateTime>

QList<Check> latestChecks(Database &db, const QString &uid)
{
    Query rows(db, R"(
        SELECT w.id,w.external_id,coalesce(a.state,'尚未检查'),a.evidence,a.checked,
               (SELECT checked FROM availability WHERE work_id=w.id AND uid=? AND state='正常'
                ORDER BY id DESC LIMIT 1)
        FROM work w LEFT JOIN availability a ON a.id=(
            SELECT id FROM availability WHERE work_id=w.id AND uid=? ORDER BY id DESC LIMIT 1)
        WHERE w.site='pixiv' ORDER BY w.id DESC)", uid, uid);
    QList<Check> result;
    while (rows.next())
    {
        auto &item = result.emplaceBack();
        item.work = rows.number();
        item.pid = rows.text(1);
        item.state = rows.text(2);
        item.evidence = rows.text(3);
        item.checked = rows.number(4);
        item.lastGood = rows.number(5);
    }
    return result;
}

void recordCheck(Database &db, const QString &uid, const QString &pid, int status, const QJsonObject &data)
{
    QString state = "网络异常";
    QString evidence = status ? QString("HTTP %1").arg(status) : "连接失败";
    if (status == 401)
    {
        state = "登录失效";
        evidence += " · 请重新核验账号";
    }
    else if (status == 403)
    {
        state = "访问受限";
    }
    else if (status == 404 || status == 410)
    {
        state = "疑似删除";
        evidence += " · 未找到，待核查";
    }
    else if (status == 429)
    {
        evidence += " · 站点限流";
    }
    else if (status == 200)
    {
        // 只采信附有对应 PID 的明确标记，不能靠错误次数或翻译后的文案推断下架。
        const auto body = data.value("body").toObject();
        const bool matches = body.value("id").toVariant().toString() == pid;
        if (matches && body.value("isDeleted").toBool())
        {
            state = "已删除";
            evidence += " · 同 PID 明确标注 isDeleted";
        }
        else if (matches && body.value("isUserDeleted").toBool())
        {
            state = "画师不可用";
            evidence += " · 同 PID 标注 isUserDeleted";
        }
        else if (data.value("error").toBool() || (matches && body.value("isPrivate").toBool()))
        {
            state = "访问受限";
            evidence += " · 站点未提供作品，原因待核查";
        }
        else
        {
            try
            {
                Pixiv::detail(pid, data);
                state = "正常";
                evidence += " · PID 与作品详情一致";
            }
            catch (const std::exception &)
            {
                evidence += " · 作品详情无效";
            }
        }
    }
    Query(db, R"(
        INSERT INTO availability(work_id,uid,checked,state,evidence)
        VALUES((SELECT id FROM work WHERE site='pixiv' AND external_id=?),?,?,?,?))",
        pid, uid, QDateTime::currentMSecsSinceEpoch(), state, evidence).next();
}
