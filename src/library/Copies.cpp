#include "Copies.h"

namespace
{
void pin(Database &db, qint64 file)
{
    Query(db, "UPDATE file_location SET manual=1 WHERE id=?", file).next();
    Query(db, "DELETE FROM hash_candidate WHERE file_id=?", file).next();
}

void unify(Database &db, const Copy &item, qint64 keep)
{
    const auto file = item.file.id;
    pin(db, keep);
    Query(db, R"(
        INSERT INTO file_ref(file_id,work_id,page,title,artist)
        SELECT ?,x.work_id,x.page,CASE WHEN x.work_id=f.work_id THEN f.title ELSE x.title END,
            CASE WHEN x.work_id=f.work_id THEN f.artist ELSE x.artist END
        FROM file_ref x JOIN file_location f ON f.id=x.file_id WHERE x.file_id=? AND x.active=1
        ON CONFLICT(file_id,work_id,page) DO UPDATE SET active=1)", keep, file).next();
    Query(db, R"(
        UPDATE original SET file_id=? WHERE file_id=? AND content_id=? AND EXISTS(
            SELECT 1 FROM file_ref x WHERE x.file_id=original.file_id AND x.work_id=original.work_id
            AND x.page=original.page_no AND x.active=1))", keep, file, item.content).next();
    Query(db, "UPDATE file_ref SET active=0 WHERE file_id=?", file).next();
}

}

QString actionName(CopyAction action)
{
    switch (action)
    {
    case CopyAction::Unify: return "统一引用";
    case CopyAction::Link: return "硬链接";
    case CopyAction::Remove: return "移出图库";
    case CopyAction::Trash: return "删除本地文件";
    case CopyAction::Ignore: return "删除并忽略";
    case CopyAction::Restore: return "恢复关联";
    case CopyAction::BlockWork: return "作品黑名单";
    case CopyAction::BlockArtist: return "画师黑名单";
    }
    throw std::invalid_argument("未知操作");
}

CopyPlan planCopy(const QList<Copy> &group, CopyAction action, int index, int reference, int keep)
{
    if (index < 0 || index >= group.size() || reference < 0 || reference >= group.at(index).refs.size())
    {
        throw std::runtime_error("请先选择文件和作品页。");
    }
    CopyPlan plan;
    plan.group = group;
    plan.action = action;
    plan.index = index;
    plan.reference = reference;
    plan.keep = keep;
    const auto &item = plan.item();
    const auto &ref = plan.ref();
    const bool trash = action == CopyAction::Trash || action == CopyAction::Ignore;
    if (action == CopyAction::Unify || action == CopyAction::Link)
    {
        if (keep < 0 || keep >= group.size() || keep == index || !group.at(keep).activeCount()
            || group.at(keep).content != item.content || !item.activeCount())
        {
            throw std::runtime_error("请指定另一处仍有引用的相同内容作为保留文件。");
        }
        if (action == CopyAction::Link && (item.file.stamp == group.at(keep).file.stamp
            || item.file.stamp.section(':', 0, 0) != group.at(keep).file.stamp.section(':', 0, 0)))
        {
            throw std::runtime_error("已经是硬链接或不在同一卷。");
        }
    }
    else if (action == CopyAction::Restore ? ref.active : !ref.active && !(trash && !item.activeCount()))
    {
        throw std::runtime_error("请核对当前关联状态。");
    }
    if (((action == CopyAction::Ignore || action == CopyAction::BlockWork) && ref.pid.isEmpty())
        || (action == CopyAction::Ignore && ref.page < 0)
        || (action == CopyAction::BlockArtist && ref.artistId.isEmpty()))
    {
        throw std::runtime_error("缺少 PID、页号或画师 UID，不能添加此规则。");
    }
    // 共享路径只解除一条关联。移出后没有任何引用的冗余路径可单独回收。
    plan.physical = trash && item.activeCount() <= 1;
    if (plan.physical)
    {
        plan.last = std::none_of(group.cbegin(), group.cend(), [&](const Copy &other)
        {
            return other.file.id != item.file.id && other.content == item.content && verified(other.file);
        });
    }
    return plan;
}

void applyCopy(Database &db, const CopyPlan &plan, bool confirmedLast, bool (*recycle)(const Location &))
{
    const auto &item = plan.item();
    const auto &file = item.file;
    const auto &ref = plan.ref();
    const auto action = plan.action;
    const bool pair = action == CopyAction::Link || action == CopyAction::Unify;
    const auto label = actionName(action) + QString(" · %1 / p%2").arg(ref.pid).arg(ref.page);
    const auto target = pair ? plan.group.at(plan.keep).file.path() : QString();
    Query(db, "INSERT INTO file_operation(file_id,source,target,hash,state) VALUES(?,?,?,?,?)",
        file.id, file.path(), target, file.hash, label + " · 待处理").next();
    const auto log = sqlite3_last_insert_rowid(db.handle());
    try
    {
        Transaction tx(db);
        const auto group = copies(db, item.content);
        if (group != plan.group || Query(db, "SELECT 1 FROM scan_run WHERE state='scanning'").next())
        {
            throw std::runtime_error("路径、版本或引用已变化，或目录正在扫描，请刷新后重试。");
        }
        const auto checked = planCopy(group, action, plan.index, plan.reference, plan.keep);
        if (plan.preserve && (!copies(db, plan.preserve->content).contains(*plan.preserve)
            || !verified(plan.preserve->file)))
        {
            throw std::runtime_error("相似图中要保留的文件或关联已变化，已停止操作。");
        }
        if (checked.last != plan.last || checked.physical != plan.physical || (checked.last && !confirmedLast))
        {
            throw std::runtime_error("最后一份有效文件须单独确认，请重新核对。");
        }
        if (action == CopyAction::BlockWork || action == CopyAction::BlockArtist)
        {
            const bool artist = action == CopyAction::BlockArtist;
            Query(db, "INSERT OR IGNORE INTO exclusion(kind,value) VALUES(?,?)",
                QString(artist ? "画师" : "作品"), artist ? ref.artistId : ref.pid).next();
        }
        else
        {
            if (!verified(file) || (pair && !verified(group.at(plan.keep).file)))
            {
                throw std::runtime_error("文件离线、已改变或摘要不符，已停止操作。");
            }
            pin(db, file.id);
            if (action == CopyAction::Unify)
            {
                unify(db, item, group.at(plan.keep).file.id);
            }
            else if (action == CopyAction::Link)
            {
                const auto stamp = replaceWithLink(file, group.at(plan.keep).file);
                Query(db, "UPDATE file_location SET stamp=? WHERE id=?", stamp, file.id).next();
            }
            else
            {
                Query(db, "UPDATE file_ref SET active=? WHERE file_id=? AND work_id=? AND page=?",
                    action == CopyAction::Restore, file.id, ref.work, ref.page).next();
                if (action == CopyAction::Ignore)
                {
                    Query(db, "INSERT OR IGNORE INTO exclusion VALUES('忽略页',?,?)", ref.pid, ref.page).next();
                }
                if (checked.physical)
                {
                    Query(db, "UPDATE file_location SET status='trashed' WHERE id=?", file.id).next();
                    if (!recycle(file))
                    {
                        throw std::runtime_error("未能确认移入回收站，请核对文件。不会改为永久删除。");
                    }
                }
            }
        }
        Query(db, "UPDATE file_operation SET state=? WHERE id=?", label + " · 完成", log).next();
        tx.commit();
    }
    catch (const std::exception &e)
    {
        Query(db, "UPDATE file_operation SET state=? WHERE id=?", label + " · " + QString::fromUtf8(e.what()), log).next();
        throw;
    }
}
